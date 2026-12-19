#include "opcserverua.h"

#include <QThread>
#include <QStringList>
#include <cstring>
#include <chrono>
#include <cmath>

// ============================================================================
// OPCServerManagerUA Implementation
// ============================================================================

OPCServerManagerUA::OPCServerManagerUA(QObject* parent)
	: QObject(parent)
	, mConnectionLost(false)
	, mClient(nullptr)  // Will be managed by unique_ptr
	, mIsInitialized(false)
	, mNamespaceIndex(DEFAULT_NAMESPACE_INDEX)
{
	// Register OPCData with Qt's meta-object system for cross-thread QueuedConnection delivery
	static const int metaTypeId1 = qRegisterMetaType<OPCServerManagerUA::OPCData>("OPCServerManagerUA::OPCData");
	static const int metaTypeId2 = qRegisterMetaType<OPCServerManagerUA::OPCData>("OPCData");
	(void)metaTypeId1;
	(void)metaTypeId2;

	// UNUSED simulator thread - commented out (real PLC MakeSurface state machine is used)
	// mLayerPrepThread = std::thread(&OPCServerManagerUA::layerPreparationWorker, this);
}

OPCServerManagerUA::~OPCServerManagerUA() {
	// Stop background polling thread BEFORE acquiring mStateMutex to prevent deadlock
	stopPolling();

	// UNUSED simulator thread cleanup - commented out
	/*
	{
		std::lock_guard<std::mutex> lock(mLayerPrepMutex);
		mStopWorker = true;
	}
	mLayerPrepCv.notify_one();
	if (mLayerPrepThread.joinable()) {
		mLayerPrepThread.join();
	}
	*/

	// ========== Scoped lock ensures mutex is held during destruction ==========
	std::scoped_lock lock(mStateMutex);

	// Disconnect and clean up OPC UA client
	disconnectFromServer();

	// Clear all allocated NodeIds before destruction
	clearAllNodeIds();

	// mClient is destroyed automatically by unique_ptr with custom deleter
}

void OPCServerManagerUA::setLogCallback(std::function<void(const QString&)> callback) {
	mLogCallback = callback;
}

void OPCServerManagerUA::log(const QString& message) {
	if (mLogCallback) {
		mLogCallback(message);
	}
	emit logMessage(message);
}

bool OPCServerManagerUA::isInitialized() const {
	std::scoped_lock lock(mStateMutex);
	return mIsInitialized;
}

bool OPCServerManagerUA::initialize() {
	// Ensure any previous polling thread is stopped before re-initializing
	stopPolling();

	{
		std::scoped_lock lock(mStateMutex);

		try {
			log("========== OPC UA Initialization Starting ==========");
			log("Connecting to OPC UA Server...");

			// ========== Reset connection loss flag on new initialization ==========
			mConnectionLost = false;

			// ========== Get server URL from environment or use default ==========
			QByteArray envUrl = qgetenv("OPC_UA_URL");
			if (!envUrl.isEmpty()) {
				mServerUrl = QString::fromLocal8Bit(envUrl);
				log(QString("OPC UA URL from OPC_UA_URL: %1").arg(mServerUrl));
			}
			else {
				mServerUrl = DEFAULT_SERVER_URL;
				log(QString("OPC UA URL (default): %1").arg(DEFAULT_SERVER_URL));
			}

			// ========== Get namespace index from environment or use default ==========
			QByteArray envNs = qgetenv("OPC_UA_NAMESPACE_INDEX");
			if (!envNs.isEmpty()) {
				bool ok;
				uint16_t nsIndex = envNs.toUInt(&ok);
				if (ok) {
					mNamespaceIndex = nsIndex;
					log(QString("OPC UA namespace index from OPC_UA_NAMESPACE_INDEX: %1").arg(mNamespaceIndex));
				}
			}
			else {
				log(QString("OPC UA namespace index (default): %1").arg(DEFAULT_NAMESPACE_INDEX));
			}

			log(QString("Configured namespace index: %1").arg(mNamespaceIndex));

			// ========== Connect to OPC UA server ==========
			log("Initiating connection phase...");
			if (!connectToServer()) {
				log("ERROR: Failed to connect to OPC UA server");
				log("========== OPC UA Initialization FAILED ==========");
				mIsInitialized = false;
				return false;
			}

			log("OPC UA Server connected successfully");

			// ========== Setup all node IDs ==========
			log("Setting up node IDs...");
			setupNodeIds();

			mIsInitialized = true;
		}
		catch (const std::exception& e) {
			log(QString("EXCEPTION during OPC UA init: %1").arg(e.what()));
			mIsInitialized = false;
			disconnectFromServer();
			return false;
		}
	}

	// Probe optional live FHPP_CTRL cylinder position & homing nodes OUTSIDE mStateMutex
	probeOptionalNodes();

	log("OPC UA Server initialized successfully");
	log("========== OPC UA Initialization COMPLETE ==========");
	return true;
}

bool OPCServerManagerUA::connectToServer() {
	// ========== Create OPC UA client via unique_ptr ==========
	// The custom deleter (UA_ClientDeleter) ensures proper cleanup

	log("Attempting to connect to server...");

	UA_Client* rawClient = UA_Client_new();
	if (!rawClient) {
		log("ERROR: Failed to create OPC UA client");
		return false;
	}

	// Transfer ownership to unique_ptr (deleter will handle disconnect/delete)
	mClient = std::move(UA_ClientPtr(rawClient));

	// ========== Configure client with default settings ==========
	UA_ClientConfig* config = UA_Client_getConfig(mClient.get());
	if (!config) {
		log("ERROR: Failed to get client config");
		mClient.reset();
		return false;
	}

	UA_ClientConfig_setDefault(config);

	// ========== Set connection timeout (extended for simulator startup) ==========
	// Increased from 5000ms to 10000ms to allow simulator time to initialize
	config->timeout = 10000;
	log(QString("Connection timeout set to 10000ms"));

	// ========== Connect to server ==========
	log(QString("Connecting to: %1").arg(mServerUrl));
	UA_StatusCode status = UA_Client_connect(mClient.get(), mServerUrl.toUtf8().constData());

	if (status != UA_STATUSCODE_GOOD) {
		log(QString("ERROR: Connection failed with status: %1")
			.arg(QString::fromUtf8(UA_StatusCode_name(status))));

		// Provide more detailed diagnostics
		if (status == UA_STATUSCODE_BADTIMEOUT) {
			log("   Hint: Connection timeout. Server may be slow to respond.");
		}
		else if (status == UA_STATUSCODE_BADCONNECTIONCLOSED ||
			status == UA_STATUSCODE_BADSESSIONCLOSED) {
			log("   Hint: Server rejected connection or connection failed. Is simulator running?");
		}
		else {
			log(QString("   Status code: %1").arg(status));
		}

		// unique_ptr will automatically delete mClient with custom deleter
		mClient.reset();
		return false;
	}

	log(QString("? Connected to OPC UA server: %1").arg(mServerUrl));
	return true;
}

void OPCServerManagerUA::disconnectFromServer() {
	// ========== Clean up OPC UA client ==========
	// Safe to call multiple times (unique_ptr handles nullptr check)
	// custom deleter ensures: UA_Client_disconnect() then UA_Client_delete()

	if (mClient) {
		// Reset unique_ptr triggers custom deleter:
		// UA_ClientDeleter::operator() calls disconnect() and delete()
		mClient.reset();
		mIsInitialized = false;
		log("OPC UA client disconnected");
	}
}

UA_NodeId OPCServerManagerUA::createNodeId(const QString& nodeIdString) {
	// ========== Create node ID with namespace index and allocated string identifier ==========
	// Format: ns=<namespace>;<identifier>
	// Example: "CECC.MaTe_DLMS.StartUpSequence.StartUp"
	// 
	// IMPORTANT: UA_NODEID_STRING_ALLOC allocates the identifier string internally.
	// The returned UA_NodeId MUST be cleared with UA_NodeId_clear() before destruction.
	// This is handled centrally in clearAllNodeIds() during shutdown.

	//QByteArray utf8Bytes = nodeIdString.toUtf8();
	//return UA_NODEID_STRING_ALLOC(mNamespaceIndex, utf8Bytes.constData());
	return UA_NODEID_STRING_ALLOC(mNamespaceIndex, nodeIdString.toUtf8().constData());
}
/*
void OPCServerManagerUA::setupNodeIds() {
	log("Setting up OPC UA node IDs...");

	// ========== MakeSurface nodes ==========
	//mNode_layersMax = createNodeId("CECC.MaTe_DLMS.MakeSurface.Z_Stacks");//s=|var|CECC-D.Application.MakeSurface.Z_Stacks
	mNode_layersMax = createNodeId("CECC-D.Application.MakeSurface.Z_Stacks");
	mNode_delta_Source = createNodeId("CECC-D.Application.MakeSurface.Delta_Source");
	mNode_delta_Sink = createNodeId("CECC-D.Application.MakeSurface.Delta_Sink");
	mNode_MakeSurface_Done = createNodeId("CECC-D.Application.MakeSurface.MakeSurface_Done");
	mNode_Marcer_Source_Cylinder_ActualPosition = createNodeId("CECC-D.Application.MakeSurface.Marcer_Source_Cylinder_ActualPosition");
	mNode_Marcer_Sink_Cylinder_ActualPosition = createNodeId("CECC-D.Application.MakeSurface.Marcer_Sink_Cylinder_ActualPosition");

	// ========== GVL nodes ==========
	mNode_StartSurfaces = createNodeId("CECC-D.Application.GVL.StartSurfaces");
	mNode_g_Marcer_Source_Cylinder_ActualPosition = createNodeId("CECC-D.Application.GVL.g_Marcer_Source_Cylinder_ActualPosition");
	mNode_g_Marcer_Sink_Cylinder_ActualPosition = createNodeId("CECC-D.Application.GVL.g_Marcer_Sink_Cylinder_ActualPosition");

	// ========== Prepare2Process nodes ==========
	mNode_LaySurface = createNodeId("CECC-D.Application.Prepare2Process.LaySurface");
	mNode_LaySurface_Done = createNodeId("CECC-D.Application.Prepare2Process.LaySurface_Done");
	mNode_Step_Sink = createNodeId("CECC-D.Application.Prepare2Process.Step_Sink");
	mNode_Step_Source = createNodeId("CECC-D.Application.Prepare2Process.Step_Source");
	mNode_Lay_Stacks = createNodeId("CECC-D.Application.Prepare2Process.Lay_Stacks");

	// ========== StartUpSequence nodes ==========
	mNode_StartUp = createNodeId("CECC-D.Application.StartUpSequence.StartUp");
	mNode_StartUp_Done = createNodeId("CECC-D.Application.StartUpSequence.StartUp_Done");

	// ========== Readback nodes (same as write nodes for OPC UA) ==========
	mNode_Marcer_Source_Cylinder_ActualPosition_Read = mNode_Marcer_Source_Cylinder_ActualPosition;
	mNode_Marcer_Sink_Cylinder_ActualPosition_Read = mNode_Marcer_Sink_Cylinder_ActualPosition;
	mNode_Z_Stacks = mNode_layersMax;
	mNode_MakeSurface_Done_Read = mNode_MakeSurface_Done;
	mNode_StartUp_Done_Read = mNode_StartUp_Done;
	mNode_g_Marcer_Source_Cylinder_ActualPosition_Read = mNode_g_Marcer_Source_Cylinder_ActualPosition;
	mNode_g_Marcer_Sink_Cylinder_ActualPosition_Read = mNode_g_Marcer_Sink_Cylinder_ActualPosition;
	mNode_LaySurface_Done_Read = mNode_LaySurface_Done;

	log(QString("? Successfully created OPC UA node IDs (namespace: %1)").arg(mNamespaceIndex));
}*/


void OPCServerManagerUA::setupNodeIds() {
	log("Setting up OPC UA node IDs (matched to CODESYS Symbol Configuration)...");

	// Prevent memory leaks if initialize() is called more than once
	clearAllNodeIds();

	// ========== MakeSurface nodes (verified in CODESYS Symbols) ==========
	mNode_Z_Stacks = createNodeId("|var|CECC-D.Application.MakeSurface.Z_Stacks");
	// mNode_layersMax = createNodeId("|var|CECC-D.Application.MakeSurface.Z_Stacks"); // Redundant alias
	mNode_delta_Source = createNodeId("|var|CECC-D.Application.MakeSurface.Delta_Source");
	mNode_delta_Sink = createNodeId("|var|CECC-D.Application.MakeSurface.Delta_Sink");
	mNode_Surfaces_Control = createNodeId("|var|CECC-D.Application.MakeSurface.Surfaces_Control");
	mNode_Source_Ready = createNodeId("|var|CECC-D.Application.MakeSurface.Source_Ready");
	mNode_Layer_Ready = createNodeId("|var|CECC-D.Application.MakeSurface.Layer_Ready");
	mNode_SurfaceStepFlag = createNodeId("|var|CECC-D.Application.MakeSurface.SurfaceStepFlag");
	// mNode_MakeSurface_Done = createNodeId("|var|CECC-D.Application.MakeSurface.MakeSurface_Done"); // Does not exist in CODESYS
	mNode_Marcer_Source_Cylinder_ActualPosition = createNodeId("|var|CECC-D.Application.MakeSurface.Marcer_Source_Cylinder_ActualPosition");
	mNode_Marcer_Sink_Cylinder_ActualPosition = createNodeId("|var|CECC-D.Application.MakeSurface.Marcer_Sink_Cylinder_ActualPosition");

	// ========== GVL nodes (verified in CODESYS Symbols) ==========
	mNode_StartSurfaces = createNodeId("|var|CECC-D.Application.GVL.StartSurfaces");
	// mNode_g_Marcer_Source_Cylinder_ActualPosition = createNodeId("|var|CECC-D.Application.GVL.g_Marcer_Source_Cylinder_ActualPosition"); // Does not exist in CODESYS
	// mNode_g_Marcer_Sink_Cylinder_ActualPosition = createNodeId("|var|CECC-D.Application.GVL.g_Marcer_Sink_Cylinder_ActualPosition");     // Does not exist in CODESYS

	// Optional FHPP_CTRL sub-member nodes (for homing verification, diagnostics, recovery & active-low E-Stop)
	mNode_Source_HomingValid = createNodeId("|var|CECC-D.Application.GVL.Marcer_Source_Cylinder.HomingValid");
	mNode_Sink_HomingValid = createNodeId("|var|CECC-D.Application.GVL.Marcer_Sink_Cylinder.HomingValid");
	mNode_Sweeper_HomingValid = createNodeId("|var|CECC-D.Application.GVL.Marcer_Sweeper.HomingValid");
	mNode_Source_Stop = createNodeId("|var|CECC-D.Application.GVL.Marcer_Source_Cylinder.Stop");
	mNode_Sink_Stop = createNodeId("|var|CECC-D.Application.GVL.Marcer_Sink_Cylinder.Stop");
	mNode_Sweeper_Stop = createNodeId("|var|CECC-D.Application.GVL.Marcer_Sweeper.Stop");
	mNode_Source_EnableDrive = createNodeId("|var|CECC-D.Application.GVL.Marcer_Source_Cylinder.EnableDrive");
	mNode_Sink_EnableDrive = createNodeId("|var|CECC-D.Application.GVL.Marcer_Sink_Cylinder.EnableDrive");
	mNode_Sweeper_EnableDrive = createNodeId("|var|CECC-D.Application.GVL.Marcer_Sweeper.EnableDrive");
	mNode_Source_Fault = createNodeId("|var|CECC-D.Application.GVL.Marcer_Source_Cylinder.Fault");
	mNode_Sink_Fault = createNodeId("|var|CECC-D.Application.GVL.Marcer_Sink_Cylinder.Fault");
	mNode_Sweeper_Fault = createNodeId("|var|CECC-D.Application.GVL.Marcer_Sweeper.Fault");
	mNode_Source_ResetFault = createNodeId("|var|CECC-D.Application.GVL.Marcer_Source_Cylinder.ResetFault");
	mNode_Sink_ResetFault = createNodeId("|var|CECC-D.Application.GVL.Marcer_Sink_Cylinder.ResetFault");
	mNode_Sweeper_ResetFault = createNodeId("|var|CECC-D.Application.GVL.Marcer_Sweeper.ResetFault");
	mNode_Source_StartTask = createNodeId("|var|CECC-D.Application.GVL.Marcer_Source_Cylinder.StartTask");
	mNode_Sink_StartTask = createNodeId("|var|CECC-D.Application.GVL.Marcer_Sink_Cylinder.StartTask");
	mNode_Sweeper_StartTask = createNodeId("|var|CECC-D.Application.GVL.Marcer_Sweeper.StartTask");

	// ========== Prepare2Process nodes (DISABLED: POU is empty & not exported in CODESYS) ==========
	// mNode_LaySurface = createNodeId("|var|CECC-D.Application.Prepare2Process.LaySurface");
	// mNode_LaySurface_Done = createNodeId("|var|CECC-D.Application.Prepare2Process.LaySurface_Done");
	// mNode_Step_Sink = createNodeId("|var|CECC-D.Application.Prepare2Process.Step_Sink");
	// mNode_Step_Source = createNodeId("|var|CECC-D.Application.Prepare2Process.Step_Source");
	// mNode_Lay_Stacks = createNodeId("|var|CECC-D.Application.Prepare2Process.Lay_Stacks");

	// ========== StartUpSequence nodes (verified in CODESYS Symbols) ==========
	mNode_StartUp = createNodeId("|var|CECC-D.Application.StartUpSequence.StartUp");
	// mNode_StartUp_Done = createNodeId("|var|CECC-D.Application.StartUpSequence.StartUp_Done"); // Does not exist in CODESYS

	// ========== Readback nodes (REDUNDANT - commented out; OPC UA uses same NodeId for read/write) ==========
	// UA_NodeId_copy(&mNode_Marcer_Source_Cylinder_ActualPosition, &mNode_Marcer_Source_Cylinder_ActualPosition_Read);
	// UA_NodeId_copy(&mNode_Marcer_Sink_Cylinder_ActualPosition, &mNode_Marcer_Sink_Cylinder_ActualPosition_Read);
	// UA_NodeId_copy(&mNode_layersMax, &mNode_Z_Stacks);
	// UA_NodeId_copy(&mNode_MakeSurface_Done, &mNode_MakeSurface_Done_Read);
	// UA_NodeId_copy(&mNode_StartUp_Done, &mNode_StartUp_Done_Read);
	// UA_NodeId_copy(&mNode_g_Marcer_Source_Cylinder_ActualPosition, &mNode_g_Marcer_Source_Cylinder_ActualPosition_Read);
	// UA_NodeId_copy(&mNode_g_Marcer_Sink_Cylinder_ActualPosition, &mNode_g_Marcer_Sink_Cylinder_ActualPosition_Read);
	// UA_NodeId_copy(&mNode_LaySurface_Done, &mNode_LaySurface_Done_Read); // Previously copied uninitialized memory!

	log(QString("Successfully created OPC UA node IDs (namespace: %1)").arg(mNamespaceIndex));
}

// ============================================================================
// Read/Write Helper Methods (Thread-Safe)
// ============================================================================

bool OPCServerManagerUA::readInt32Node(const UA_NodeId& nodeId, int& value, bool logErrors) {
	if (UA_NodeId_isNull(&nodeId)) {
		return false;
	}

	UA_Variant variant;
	UA_Variant_init(&variant);
	UA_StatusCode status = UA_STATUSCODE_BADINTERNALERROR;

	{
		// Lock both mutexes together to prevent dangling mClient pointer during disconnect
		std::scoped_lock lock(mUaCallMutex, mStateMutex);

		if (mConnectionLost || !mClient || !mIsInitialized) {
			return false;
		}

		status = UA_Client_readValueAttribute(mClient.get(), nodeId, &variant);
	}
	// Locks released before logging or handleConnectionLoss()

	if (status != UA_STATUSCODE_GOOD) {
		UA_Variant_clear(&variant);
		if (status == UA_STATUSCODE_BADCONNECTIONCLOSED ||
			status == UA_STATUSCODE_BADSESSIONCLOSED) {
			handleConnectionLoss(QString::fromUtf8(UA_StatusCode_name(status)));
		}
		else if (logErrors) {
			log(QString("ERROR: Failed to read Int32/Int16 node: %1")
				.arg(QString::fromUtf8(UA_StatusCode_name(status))));
		}
		return false;
	}

	// Type check and value extraction (guard against null variant.type/data)
	if (variant.type == &UA_TYPES[UA_TYPES_INT32] && variant.data) {
		value = *static_cast<int32_t*>(variant.data);
		UA_Variant_clear(&variant);
		return true;
	}
	else if (variant.type == &UA_TYPES[UA_TYPES_INT16] && variant.data) {
		// Handle INT16 case (CODESYS INT: Z_Stacks, Surfaces_Control)
		value = static_cast<int>(*static_cast<int16_t*>(variant.data));
		UA_Variant_clear(&variant);
		return true;
	}
	else if (variant.type == &UA_TYPES[UA_TYPES_UINT32] && variant.data) {
		value = static_cast<int>(*static_cast<uint32_t*>(variant.data));
		UA_Variant_clear(&variant);
		return true;
	}
	else if (variant.type == &UA_TYPES[UA_TYPES_UINT16] && variant.data) {
		value = static_cast<int>(*static_cast<uint16_t*>(variant.data));
		UA_Variant_clear(&variant);
		return true;
	}
	else if (variant.type == &UA_TYPES[UA_TYPES_FLOAT] && variant.data) {
		value = static_cast<int>(std::lround(*static_cast<float*>(variant.data)));
		UA_Variant_clear(&variant);
		return true;
	}
	else if (variant.type == &UA_TYPES[UA_TYPES_DOUBLE] && variant.data) {
		value = static_cast<int>(std::lround(*static_cast<double*>(variant.data)));
		UA_Variant_clear(&variant);
		return true;
	}
	else {
		if (logErrors) {
			log(QString("ERROR: Node type mismatch (expected numeric, got %1)")
				.arg(variant.type ? variant.type->typeName : "null"));
		}
		UA_Variant_clear(&variant);
		return false;
	}
}

bool OPCServerManagerUA::readBoolNode(const UA_NodeId& nodeId, bool& value, bool logErrors) {
	if (UA_NodeId_isNull(&nodeId)) {
		return false;
	}

	UA_Variant variant;
	UA_Variant_init(&variant);
	UA_StatusCode status = UA_STATUSCODE_BADINTERNALERROR;

	{
		// Lock both mutexes together to prevent dangling mClient pointer during disconnect
		std::scoped_lock lock(mUaCallMutex, mStateMutex);

		if (mConnectionLost || !mClient || !mIsInitialized) {
			return false;
		}

		status = UA_Client_readValueAttribute(mClient.get(), nodeId, &variant);
	}
	// Locks released before logging or handleConnectionLoss()

	if (status != UA_STATUSCODE_GOOD) {
		UA_Variant_clear(&variant);
		if (status == UA_STATUSCODE_BADCONNECTIONCLOSED ||
			status == UA_STATUSCODE_BADSESSIONCLOSED) {
			handleConnectionLoss(QString::fromUtf8(UA_StatusCode_name(status)));
		}
		else if (logErrors) {
			log(QString("ERROR: Failed to read Bool node: %1")
				.arg(QString::fromUtf8(UA_StatusCode_name(status))));
		}
		return false;
	}

	// Type check and value extraction (guard against null variant.type/data)
	if (variant.type == &UA_TYPES[UA_TYPES_BOOLEAN] && variant.data) {
		value = *static_cast<UA_Boolean*>(variant.data);
		UA_Variant_clear(&variant);
		return true;
	}
	else {
		if (logErrors) {
			log(QString("ERROR: Node type mismatch (expected Boolean, got %1)")
				.arg(variant.type ? variant.type->typeName : "null"));
		}
		UA_Variant_clear(&variant);
		return false;
	}
}

bool OPCServerManagerUA::writeInt32Node(const UA_NodeId& nodeId, int value) {
	if (UA_NodeId_isNull(&nodeId)) {
		return false;
	}

	// ========== Stage 1: Fast Stack Setup (Zero Heap Allocation) ==========
	UA_Variant variant;
	UA_Variant_init(&variant);
	UA_Int32 val = static_cast<UA_Int32>(value);

	// Notice: setScalar instead of setScalarCopy. 
	// It safely points to the stack variable 'val'. No UA_Variant_clear needed!
	UA_Variant_setScalar(&variant, &val, &UA_TYPES[UA_TYPES_INT32]);

	UA_StatusCode status;

	// ========== Stage 2: Thread-Safe Network Call ==========
	{
		// Lock both mutexes safely to prevent deadlocks and dangling pointers
		std::scoped_lock lock(mUaCallMutex, mStateMutex);

		if (mConnectionLost || !mClient || !mIsInitialized) {
			log("OPC UA not initialized - cannot write Int32 node");
			return false;
		}

		status = UA_Client_writeValueAttribute(mClient.get(), nodeId, &variant);
	}
	// Locks released.

	// ========== Stage 3: Error Handling ==========
	if (status != UA_STATUSCODE_GOOD) {
		if (status == UA_STATUSCODE_BADCONNECTIONCLOSED ||
			status == UA_STATUSCODE_BADSESSIONCLOSED) {
			handleConnectionLoss(QString::fromUtf8(UA_StatusCode_name(status)));
		}
		else {
			log(QString("ERROR: Failed to write Int32 node: %1")
				.arg(QString::fromUtf8(UA_StatusCode_name(status))));
		}
		return false;
	}

	return true;
}
bool OPCServerManagerUA::writeInt16Node(const UA_NodeId& nodeId, int16_t value) {
	if (UA_NodeId_isNull(&nodeId)) {
		return false;
	}
	// ========== Fast Stack Setup (Zero Heap Allocation) ==========
	UA_Variant variant;
	UA_Variant_init(&variant);
	UA_Int16 val = static_cast<UA_Int16>(value);

	// Explicitly use INT16 to match the PLC's Z_Stacks definition
	UA_Variant_setScalar(&variant, &val, &UA_TYPES[UA_TYPES_INT16]);

	UA_StatusCode status;

	// ========== Thread-Safe Network Call ==========
	{
		std::scoped_lock lock(mUaCallMutex, mStateMutex);

		if (mConnectionLost || !mClient || !mIsInitialized) {
			log("OPC UA not initialized - cannot write Int16 node");
			return false;
		}

		status = UA_Client_writeValueAttribute(mClient.get(), nodeId, &variant);
	}

	// ========== Error Handling ==========
	if (status != UA_STATUSCODE_GOOD) {
		if (status == UA_STATUSCODE_BADCONNECTIONCLOSED ||
			status == UA_STATUSCODE_BADSESSIONCLOSED) {
			handleConnectionLoss(QString::fromUtf8(UA_StatusCode_name(status)));
		}
		else {
			log(QString("ERROR: Failed to write Int16 node: %1")
				.arg(QString::fromUtf8(UA_StatusCode_name(status))));
		}
		return false;
	}

	return true;
}
bool OPCServerManagerUA::writeBoolNode(const UA_NodeId& nodeId, bool value, bool logErrors) {
	if (UA_NodeId_isNull(&nodeId)) {
		return false;
	}

	// ========== Stage 1: Fast Stack Setup (Zero Heap Allocation) ==========
	UA_Variant variant;
	UA_Variant_init(&variant);
	UA_Boolean val = value;

	// setScalar points to the stack variable 'val'
	UA_Variant_setScalar(&variant, &val, &UA_TYPES[UA_TYPES_BOOLEAN]);

	UA_StatusCode status;

	// ========== Stage 2: Thread-Safe Network Call ==========
	{
		std::scoped_lock lock(mUaCallMutex, mStateMutex);

		if (mConnectionLost || !mClient || !mIsInitialized) {
			if (logErrors) {
				log("OPC UA not initialized - cannot write Bool node");
			}
			return false;
		}

		status = UA_Client_writeValueAttribute(mClient.get(), nodeId, &variant);
	}

	// ========== Stage 3: Error Handling ==========
	if (status != UA_STATUSCODE_GOOD) {
		if (status == UA_STATUSCODE_BADCONNECTIONCLOSED ||
			status == UA_STATUSCODE_BADSESSIONCLOSED) {
			handleConnectionLoss(QString::fromUtf8(UA_StatusCode_name(status)));
		}
		else if (logErrors) {
			log(QString("ERROR: Failed to write Bool node: %1")
				.arg(QString::fromUtf8(UA_StatusCode_name(status))));
		}
		return false;
	}

	return true;
}
// ============================================================================
// Public OPC Operations (Same Interface as OPC DA)
// ============================================================================

bool OPCServerManagerUA::readData(OPCData& data) {
	// ========== Stage 1: Quick state check to detect obvious connection loss ==========
	{
		std::scoped_lock lock(mStateMutex);

		if (mConnectionLost || !mClient || !mIsInitialized) {
			return false;
		}
	}
	// mStateMutex released - now safe to perform I/O operations

	try {
		// ========== Stage 2: Read verified CODESYS PLC nodes ==========
		int tempInt = 0;
		bool coreSuccess = true;
		bool cylReadOk = false;
		bool surfacesControlRead = false;
		int surfacesControl = 0;
		bool startUpActive = false;

		// Read cylinder positions:
		//   - MakeSurface.Marcer_*_ActualPosition: POU snapshot/step position
		//   - GVL.Marcer_*_Cylinder.<ActualPosition>: live Festo FHPP_CTRL axis feedback (when exported in CODESYS)
		int makeSurfSrc = 0;
		int makeSurfSink = 0;
		const bool makeSurfSrcOk = readInt32Node(mNode_Marcer_Source_Cylinder_ActualPosition, makeSurfSrc);
		const bool makeSurfSinkOk = readInt32Node(mNode_Marcer_Sink_Cylinder_ActualPosition, makeSurfSink);

		if (makeSurfSrcOk) {
			data.sourceCylPosition = makeSurfSrc;
			data.g_sourceCylPosition = makeSurfSrc;
			cylReadOk = true;
		}
		else {
			coreSuccess = false;
		}

		if (makeSurfSinkOk) {
			data.sinkCylPosition = makeSurfSink;
			data.g_sinkCylPosition = makeSurfSink;
			cylReadOk = true;
		}
		else {
			coreSuccess = false;
		}

		// Override live position displays when GVL FHPP_CTRL live actual-position nodes are available
		if (mLiveSourcePosSupported.load() && readInt32Node(mNode_Live_Source_ActualPosition, tempInt, false)) {
			data.sourceCylPosition = tempInt;
			data.g_sourceCylPosition = makeSurfSrcOk ? makeSurfSrc : tempInt;
			cylReadOk = true;
		}
		if (mLiveSinkPosSupported.load() && readInt32Node(mNode_Live_Sink_ActualPosition, tempInt, false)) {
			data.sinkCylPosition = tempInt;
			data.g_sinkCylPosition = makeSurfSinkOk ? makeSurfSink : tempInt;
			cylReadOk = true;
		}

		// Read remaining stack count (CODESYS INT -> Int16, handled by readInt32Node)
		if (readInt32Node(mNode_Z_Stacks, tempInt)) {
			data.stacksLeft = tempInt;
		}
		else {
			coreSuccess = false;
		}

		// Read MakeSurface state machine register (CODESYS INT -> Int16)
		// 0=Idle, 1=Sink init, 2=Source init (waits Source_Ready), 3=Layer wait (waits Layer_Ready),
		// 4=Source step, 5=Sweeper fwd (Rec 1), 6=Sweeper return (Rec 4) -> back to 3 or 0
		if (readInt32Node(mNode_Surfaces_Control, tempInt)) {
			surfacesControl = tempInt;
			surfacesControlRead = true;
		}
		else {
			coreSuccess = false;
		}

		// Read StartUpSequence.StartUp (PLC clears it to FALSE at Homing_State = 5)
		if (!readBoolNode(mNode_StartUp, startUpActive)) {
			coreSuccess = false;
		}

		// Optional: verify homing directly via GVL FHPP_CTRL sub-members (only queried if probe succeeded)
		bool srcHomed = false, sinkHomed = false, sweeperHomed = false;
		bool homingReadable = mHomingNodesSupported.load() &&
			readBoolNode(mNode_Source_HomingValid, srcHomed, false) &&
			readBoolNode(mNode_Sink_HomingValid, sinkHomed, false) &&
			readBoolNode(mNode_Sweeper_HomingValid, sweeperHomed, false);

		if (homingReadable) {
			data.startUpDone = (srcHomed && sinkHomed && sweeperHomed && !startUpActive) ? 1 : 0;
			if (data.startUpDone) {
				mStartUpCompleted = true;
			}
		}
		else {
			// Fallback when HomingValid sub-nodes are not readable: infer from StartUp falling back to FALSE
			if (mStartUpRequested && !startUpActive) {
				mStartUpCompleted = true;
			}
			data.startUpDone = mStartUpCompleted ? 1 : 0;
		}

		if (surfacesControlRead) {
			const int prevSc = mLastSurfacesControl.exchange(surfacesControl);
			if (prevSc != surfacesControl) {
				log(QString("[PLC] MakeSurface.Surfaces_Control: %1 -> %2 (Z_Stacks=%3)")
					.arg(prevSc).arg(surfacesControl).arg(data.stacksLeft));
			}

			// Derive Ready2Powder: PLC is parked in State 3 waiting for Layer_Ready (or State 0 after completing init)
			data.ready2Powder = (surfacesControl == 3) ? 1 : 0;

			// Derive powderSurfaceDone rising edge from real MakeSurface sweep completion (States 4/5/6 -> 3 or 0)
			// ProcessController::onOPCDataUpdated watches FALSE -> TRUE to wake ScanStreamingManager
			if (mLayerPrepPending) {
				if (surfacesControl >= 4 && surfacesControl <= 6) {
					mLayerSawSweepState = true;
				}
				else if (!mLayerSawSweepState && surfacesControl == 3) {
					const int initStacks = mPendingInitialZStacks.load();
					if (initStacks > 0 && data.stacksLeft < initStacks) {
						// Z_Stacks already decremented during sweep
						mLayerSawSweepState = true;
					} else {
						// Arrived at State 3 after initial positioning (0->1->2->3); ensure Layer_Ready is asserted
						bool layerReadyNow = true;
						if (readBoolNode(mNode_Layer_Ready, layerReadyNow, false) && !layerReadyNow) {
							log("PLC arrived at State 3 while layer prep pending with Layer_Ready=FALSE -> asserting Layer_Ready=TRUE");
							writeBoolNode(mNode_Layer_Ready, true, false);
						}
					}
				}

				if (mLayerSawSweepState && (surfacesControl == 3 || surfacesControl == 0)) {
					mLayerPrepPending = false;
					mLayerSawSweepState = false;
					mPendingInitialZStacks.store(0);
					mLayerPreparedLatched = true;
					const uint64_t sweepSeq = ++mCompletedSweepSequence;
					log(QString("PLC recoater sweep #%1 complete (Surfaces_Control=%2, Z_Stacks=%3)")
						.arg(sweepSeq).arg(surfacesControl).arg(data.stacksLeft));
				}
			}
		}
		data.powderSurfaceDone = mLayerPreparedLatched ? 1 : 0;
		data.completedSweepSequence = mCompletedSweepSequence.load();

		// PREVIOUS CODE (DISABLED): The following 5 nodes do not exist in the CODESYS project,
		// which caused readData() to ALWAYS fail and NEVER emit dataUpdated(data):
		/*
		bool tempBool;
		if (readBoolNode(mNode_MakeSurface_Done_Read, tempBool)) {
			data.ready2Powder = tempBool ? 1 : 0;
		}
		else {
			success = false;
		}

		if (readBoolNode(mNode_StartUp_Done_Read, tempBool)) {
			data.startUpDone = tempBool ? 1 : 0;
		}
		else {
			success = false;
		}

		if (readInt32Node(mNode_g_Marcer_Source_Cylinder_ActualPosition_Read, tempInt)) {
			data.g_sourceCylPosition = tempInt;
		}
		else {
			success = false;
		}

		if (readInt32Node(mNode_g_Marcer_Sink_Cylinder_ActualPosition_Read, tempInt)) {
			data.g_sinkCylPosition = tempInt;
		}
		else {
			success = false;
		}

		if (readBoolNode(mNode_LaySurface_Done_Read, tempBool)) {
			data.powderSurfaceDone = tempBool ? 1 : 0;
		}
		else {
			success = false;
		}
		*/

		// ========== Stage 3: Emit signal OUTSIDE locks ==========
		if (coreSuccess || cylReadOk) {
			emit dataUpdated(data);
		}

		return coreSuccess;
	}
	catch (const std::exception& e) {
		log(QString("ERROR: Exception during OPC UA read: %1").arg(e.what()));
		return false;
	}
}

bool OPCServerManagerUA::writeStartUp(bool value) {
	// ========== Quick state check ==========
	{
		std::scoped_lock lock(mStateMutex);

		if (mConnectionLost || !mIsInitialized) {
			log("ERROR: StartUp node not initialized");
			return false;
		}
	}

	// ========== Perform write outside state mutex ==========
	if (writeBoolNode(mNode_StartUp, value)) {
		if (value) {
			mStartUpRequested = true;
			mStartUpCompleted = false;
			log("Startup command sent to PLC (Note: CODESYS StartUpSequence executes once per PLC boot/reset)");
		}
		else {
			mStartUpRequested = false;
			log("Startup flag cleared on PLC (OPC UA)");
		}
		return true;
	}
	return false;
}

bool OPCServerManagerUA::writePowderFillParameters(int layers, int deltaSource, int deltaSink) {
	// ========== Quick state check ==========
	{
		std::scoped_lock lock(mStateMutex);

		if (mConnectionLost || !mIsInitialized) {
			log("ERROR: Required OPC UA nodes not initialized");
			return false;
		}
	}

	// ========== Perform writes outside state mutex ==========
	try {
		// Verify Festo FHPP_CTRL drive health & release any active-low Stop=FALSE left from a prior E-Stop
		checkAndPrepareDrivesForMotion();

		// If MakeSurface was left stuck in a non-idle state (e.g. State 1/2/3), reset cleanly to State 0 first
		int prevSc = 0;
		if (readInt32Node(mNode_Surfaces_Control, prevSc, false) && prevSc != 0) {
			log(QString("Resetting previous MakeSurface state (Surfaces_Control=%1 -> 0) before Powder Fill").arg(prevSc));
			writeBoolNode(mNode_StartSurfaces, false, false);
			writeBoolNode(mNode_Layer_Ready, false, false);
			writeBoolNode(mNode_Source_Ready, false, false);
			writeInt16Node(mNode_Surfaces_Control, 0);
			writeBoolNode(mNode_Sink_StartTask, false, false);
			writeBoolNode(mNode_Source_StartTask, false, false);
			writeBoolNode(mNode_Sweeper_StartTask, false, false);
			QThread::msleep(150);
		}

		QThread::msleep(OPERATION_SLEEP_MS);

		// 1. Z_Stacks (CODESYS INT -> Int16)
		// if (!writeInt16Node(mNode_layersMax, static_cast<int16_t>(layers))) return false; // Redundant alias
		if (!writeInt16Node(mNode_Z_Stacks, static_cast<int16_t>(layers))) return false;
		QThread::msleep(OPERATION_SLEEP_MS);

		// 2. Deltas (CODESYS DINT -> Int32)
		if (!writeInt32Node(mNode_delta_Source, deltaSource)) return false;
		QThread::msleep(OPERATION_SLEEP_MS);
		if (!writeInt32Node(mNode_delta_Sink, deltaSink)) return false;
		QThread::msleep(OPERATION_SLEEP_MS);

		// 3. Handshake interlocks required by CODESYS MakeSurface:
		//    - Source_Ready=TRUE prevents MakeSurface from stalling forever in State 2
		//    - Layer_Ready=FALSE holds MakeSurface cleanly in State 3 after initial positioning
		if (!writeBoolNode(mNode_Source_Ready, true)) return false;
		QThread::msleep(OPERATION_SLEEP_MS);
		if (!writeBoolNode(mNode_Layer_Ready, false)) return false;
		QThread::msleep(OPERATION_SLEEP_MS);

		// Reset client-side layer sweep tracker before starting a new sequence
		mLayerPrepPending = false;
		mLayerSawSweepState = false;
		mLayerPreparedLatched = false;

		// 4. Rising edge trigger (GVL.StartSurfaces)
		writeBoolNode(mNode_StartSurfaces, false); // Reset trigger
		QThread::msleep(100);                      // Wait for PLC scan cycle
		if (!writeBoolNode(mNode_StartSurfaces, true)) return false; // FIRE!

		QThread::msleep(500);

		log(QString("Powder fill parameters sent to PLC (Z_Stacks=%1, DeltaSource=%2, DeltaSink=%3, Source_Ready=TRUE)")
			.arg(layers).arg(deltaSource).arg(deltaSink));
		return true;
	}
	catch (const std::exception& e) {
		log(QString("ERROR: Exception writing powder fill parameters: %1").arg(e.what()));
		return false;
	}
}

bool OPCServerManagerUA::writeLayerParameters(int layers, int deltaSource, int deltaSink) {
	// ========== Quick state check ==========
	{
		std::scoped_lock lock(mStateMutex);

		if (mConnectionLost || !mIsInitialized) {
			log("ERROR: Layer nodes not initialized");
			return false;
		}
	}

	// ========== Perform writes outside state mutex ==========
	try {
		// PREVIOUS CODE (DISABLED): Targeted non-existent/uninitialized Prepare2Process.* nodes
		// and used a hardcoded 5-second simulator sleep + fake LaySurface_Done=TRUE.
		/*
		if (!writeBoolNode(mNode_LaySurface_Done, false)) {
			log("ERROR: Failed to reset LaySurface_Done before layer preparation");
			return false;
		}
		if (!writeInt32Node(mNode_Lay_Stacks, layers)) return false;
		QThread::msleep(OPERATION_SLEEP_MS);
		if (!writeInt32Node(mNode_Step_Source, deltaSource)) return false;
		QThread::msleep(OPERATION_SLEEP_MS);
		if (!writeInt32Node(mNode_Step_Sink, deltaSink)) return false;
		QThread::msleep(OPERATION_SLEEP_MS);
		if (!writeBoolNode(mNode_LaySurface, true)) return false;
		QThread::msleep(5000);
		if (!writeBoolNode(mNode_LaySurface_Done, true)) return false;
		return true;
		*/

		// Real CODESYS MakeSurface handshake:
		//   State 0 (Idle) -> write Z_Stacks, Source_Ready=TRUE, Layer_Ready=TRUE, StartSurfaces=TRUE
		//   State 1/2 (Init positioning) -> ensure Source_Ready=TRUE and Layer_Ready=TRUE
		//   State 3 (Layer wait) -> preserve active Z_Stacks countdown (if >0), set Layer_Ready=TRUE
		//   State 4/5/6 (Sweeping) -> PLC clears Layer_Ready=FALSE in State 4, sweeps, decrements Z_Stacks
		//   readData() sets powderSurfaceDone=1 once Surfaces_Control returns from 4..6 to 3 or 0.

		// Disarm sweep detector BEFORE preparing PLC registers so background polling cannot
		// prematurely trigger against the previous layer's Z_Stacks value while we write deltas.
		mLayerPrepPending = false;
		mLayerPreparedLatched = false;
		mLayerSawSweepState = false;
		mPendingInitialZStacks.store(0);

		// Guard against zero/negative deltas (which stall MakeSurface State 4 cylinder motion)
		if (deltaSource <= 0) {
			int existingSrc = 0;
			if (readInt32Node(mNode_delta_Source, existingSrc, false) && existingSrc > 0) {
				deltaSource = existingSrc;
			} else {
				deltaSource = 50;
			}
			log(QString("WARNING: Requested Delta_Source <= 0; using %1 microns").arg(deltaSource));
		}
		if (deltaSink <= 0) {
			int existingSink = 0;
			if (readInt32Node(mNode_delta_Sink, existingSink, false) && existingSink > 0) {
				deltaSink = existingSink;
			} else {
				deltaSink = 50;
			}
			log(QString("WARNING: Requested Delta_Sink <= 0; using %1 microns").arg(deltaSink));
		}

		int surfacesControl = 0;
		int currentZStacks = 0;
		const bool scOk = readInt32Node(mNode_Surfaces_Control, surfacesControl);
		const bool zsOk = readInt32Node(mNode_Z_Stacks, currentZStacks);
		log(QString("PLC state before layer trigger: Surfaces_Control=%1 (readOk=%2), Z_Stacks=%3 (readOk=%4)")
			.arg(surfacesControl).arg(scOk).arg(currentZStacks).arg(zsOk));

		// Only run 15-node Festo FHPP_CTRL health/recovery check when NOT already cleanly parked at State 3
		if (surfacesControl != 3) {
			checkAndPrepareDrivesForMotion();
		}

		if (!writeInt32Node(mNode_delta_Source, deltaSource)) {
			return false;
		}
		QThread::msleep(OPERATION_SLEEP_MS);

		if (!writeInt32Node(mNode_delta_Sink, deltaSink)) {
			return false;
		}
		QThread::msleep(OPERATION_SLEEP_MS);

		const int requestedStacks = (layers > 0) ? layers : 1;

		// Detect & recover if MakeSurface is STALLED in an intermediate state (1, 2, 4, 5, or 6)
		// from an earlier stopped/interrupted command (where FHPP StartTask rising edge was already consumed).
		if (surfacesControl != 0 && surfacesControl != 3) {
			int srcPos0 = 0, sinkPos0 = 0;
			const UA_NodeId& srcPosNode = mLiveSourcePosSupported.load()
				? mNode_Live_Source_ActualPosition : mNode_Marcer_Source_Cylinder_ActualPosition;
			const UA_NodeId& sinkPosNode = mLiveSinkPosSupported.load()
				? mNode_Live_Sink_ActualPosition : mNode_Marcer_Sink_Cylinder_ActualPosition;

			readInt32Node(srcPosNode, srcPos0, false);
			readInt32Node(sinkPosNode, sinkPos0, false);
			QThread::msleep(300);

			int srcPos1 = srcPos0, sinkPos1 = sinkPos0, scAfter = surfacesControl;
			readInt32Node(srcPosNode, srcPos1, false);
			readInt32Node(sinkPosNode, sinkPos1, false);
			readInt32Node(mNode_Surfaces_Control, scAfter, false);
			readInt32Node(mNode_Z_Stacks, currentZStacks, false);

			if (scAfter == surfacesControl && srcPos1 == srcPos0 && sinkPos1 == sinkPos0) {
				log(QString("WARNING: MakeSurface is stalled in Surfaces_Control=%1 (no drive motion). Resetting to State 0 and re-triggering cleanly...")
					.arg(surfacesControl));
				writeBoolNode(mNode_StartSurfaces, false, false);
				writeBoolNode(mNode_Layer_Ready, false, false);
				writeBoolNode(mNode_Source_Ready, false, false);
				writeInt16Node(mNode_Surfaces_Control, 0);
				writeBoolNode(mNode_Sink_StartTask, false, false);
				writeBoolNode(mNode_Source_StartTask, false, false);
				writeBoolNode(mNode_Sweeper_StartTask, false, false);
				QThread::msleep(150);
				surfacesControl = 0;
			} else {
				surfacesControl = scAfter;
			}
		}

		if (surfacesControl == 0) {
			// PLC is idle: start full MakeSurface cycle (0 -> 1 -> 2 -> 3 -> 4 -> 5 -> 6)
			if (!writeInt16Node(mNode_Z_Stacks, static_cast<int16_t>(requestedStacks))) {
				return false;
			}
			QThread::msleep(OPERATION_SLEEP_MS);

			if (!writeBoolNode(mNode_Source_Ready, true)) {
				return false;
			}
			QThread::msleep(OPERATION_SLEEP_MS);

			if (!writeBoolNode(mNode_Layer_Ready, true)) {
				return false;
			}
			QThread::msleep(OPERATION_SLEEP_MS);

			writeBoolNode(mNode_StartSurfaces, false);
			QThread::msleep(100);
			if (!writeBoolNode(mNode_StartSurfaces, true)) {
				return false;
			}

			// Arm detector ONLY AFTER Z_Stacks and StartSurfaces=TRUE have been written
			mPendingInitialZStacks.store(requestedStacks);
			mLayerSawSweepState = false;
			mLayerPrepPending = true;

			log(QString("Layer requested from idle (Z_Stacks=%1, Delta=%2/%3) - StartSurfaces=TRUE, Source_Ready=TRUE, Layer_Ready=TRUE")
				.arg(requestedStacks).arg(deltaSource).arg(deltaSink));
		}
		else if (surfacesControl == 1 || surfacesControl == 2) {
			// Initial Sink/Source positioning actively moving: update Z_Stacks & release interlocks
			const int targetStacks = (currentZStacks >= requestedStacks) ? currentZStacks : requestedStacks;
			if (currentZStacks < requestedStacks) {
				writeInt16Node(mNode_Z_Stacks, static_cast<int16_t>(requestedStacks));
			}
			if (!writeBoolNode(mNode_Source_Ready, true)) {
				return false;
			}
			if (!writeBoolNode(mNode_Layer_Ready, true)) {
				return false;
			}

			mPendingInitialZStacks.store(targetStacks);
			mLayerSawSweepState = false;
			mLayerPrepPending = true;

			log(QString("Layer requested while actively positioning (Surfaces_Control=%1, Z_Stacks=%2) - Source_Ready=TRUE, Layer_Ready=TRUE")
				.arg(surfacesControl).arg(targetStacks));
		}
		else if (surfacesControl == 3) {
			// Parked at layer boundary: ensure Z_Stacks covers remaining build layers
			// so PLC stays in State 3 between layers instead of dropping to State 0 early.
			const int targetStacks = (currentZStacks >= requestedStacks) ? currentZStacks : requestedStacks;
			if (currentZStacks < requestedStacks) {
				if (!writeInt16Node(mNode_Z_Stacks, static_cast<int16_t>(requestedStacks))) {
					return false;
				}
				QThread::msleep(OPERATION_SLEEP_MS);
			}

			writeBoolNode(mNode_Source_Ready, true);

			// Update mPendingInitialZStacks BEFORE pulsing Layer_Ready=TRUE and arming mLayerPrepPending
			mPendingInitialZStacks.store(targetStacks);
			mLayerSawSweepState = false;

			if (!writeBoolNode(mNode_Layer_Ready, true)) {
				mPendingInitialZStacks.store(0);
				return false;
			}

			mLayerPrepPending = true;

			log(QString("Next layer triggered at State 3 (Z_Stacks=%1, Delta=%2/%3) - Layer_Ready=TRUE")
				.arg(targetStacks).arg(deltaSource).arg(deltaSink));
		}
		else {
			// Already sweeping (States 4, 5, or 6)
			mPendingInitialZStacks.store(currentZStacks);
			mLayerSawSweepState = true;
			mLayerPrepPending = true;
			log(QString("Layer sweep already active (Surfaces_Control=%1) - waiting for return to State 3/0")
				.arg(surfacesControl));
		}

		return true;
	}
	catch (const std::exception& e) {
		mLayerPrepPending = false;
		log(QString("ERROR: Exception writing layer parameters: %1").arg(e.what()));
		return false;
	}
}

bool OPCServerManagerUA::writeBottomLayerParameters(int layers, int deltaSource, int deltaSink) {
	// ========== Quick state check ==========
	{
		std::scoped_lock lock(mStateMutex);

		if (mConnectionLost || !mIsInitialized) {
			log("ERROR: Bottom layer nodes not initialized");
			return false;
		}
	}

	// ========== Perform writes outside state mutex ==========
	// PREVIOUS CODE (DISABLED): Targeted non-existent/uninitialized Prepare2Process.* nodes.
	/*
	try {
		if (!writeInt32Node(mNode_Lay_Stacks, layers)) return false;
		QThread::msleep(1000);
		if (!writeInt32Node(mNode_Step_Source, deltaSource)) return false;
		QThread::msleep(1000);
		if (!writeInt32Node(mNode_Step_Sink, deltaSink)) return false;
		QThread::msleep(1000);
		if (!writeBoolNode(mNode_LaySurface, true)) return false;
		QThread::msleep(500);
		log("Bottom layer parameters sent to PLC (OPC UA)");
		return true;
	}
	catch (const std::exception& e) {
		log(QString("ERROR: Exception writing bottom layer parameters: %1").arg(e.what()));
		return false;
	}
	*/
	if (layers > 1) {
		log(QString("NOTE: CODESYS MakeSurface executes one recoater sweep per Layer_Ready pulse (requested %1 layers; triggering next sweep).")
			.arg(layers));
	}
	return writeLayerParameters(layers, deltaSource, deltaSink);
}

bool OPCServerManagerUA::writeStopProcess() {
	bool canWrite = false;
	{
		std::scoped_lock lock(mStateMutex);
		if (mConnectionLost) {
			return false;
		}
		canWrite = (mIsInitialized && mClient);
	}

	// Reset client-side layer handshake flags so a subsequent run starts completely clean
	mLayerPrepPending = false;
	mLayerSawSweepState = false;
	mLayerPreparedLatched = false;

	if (!canWrite) {
		return false;
	}

	// Return MakeSurface state machine cleanly to Idle (0) without latching active-low FHPP Stop=FALSE
	writeBoolNode(mNode_Layer_Ready, false, false);
	writeBoolNode(mNode_Source_Ready, false, false);
	writeBoolNode(mNode_StartSurfaces, false, false);
	writeInt16Node(mNode_Surfaces_Control, 0);
	writeInt16Node(mNode_Z_Stacks, 0);

	log("PLC MakeSurface state reset to Idle (Surfaces_Control=0, Z_Stacks=0, interlocks cleared)");
	return true;
}

bool OPCServerManagerUA::writeReleaseDriveStops() {
	bool canWrite = false;
	{
		std::scoped_lock lock(mStateMutex);
		canWrite = (!mConnectionLost && mIsInitialized && mClient);
	}

	if (!canWrite) {
		return false;
	}

	// Release active-low Stop (TRUE = permitted to move) on Festo FHPP_CTRL drives if exported
	const bool s1 = writeBoolNode(mNode_Source_Stop, true, false);
	const bool s2 = writeBoolNode(mNode_Sink_Stop, true, false);
	const bool s3 = writeBoolNode(mNode_Sweeper_Stop, true, false);
	if (s1 || s2 || s3) {
		log("Festo FHPP_CTRL drive Stop interlocks released (Stop=TRUE)");
	}
	return true;
}

bool OPCServerManagerUA::writeEmergencyStop() {
	// ========== Quick state check (MUST release mStateMutex before calling write*Node!) ==========
	bool canWrite = false;
	{
		std::scoped_lock lock(mStateMutex);

		if (mConnectionLost) {
			// Still log even if disconnected
			log("ERROR: Cannot send emergency stop - connection lost");
			return false;
		}

		canWrite = (mIsInitialized && mClient);

		// PREVIOUS CODE (DISABLED - DEADLOCK BUG!):
		// Calling writeBoolNode() while holding non-recursive mStateMutex caused an immediate
		// self-deadlock because writeBoolNode() also locks std::scoped_lock(mUaCallMutex, mStateMutex).
		/*
		if (mIsInitialized && mClient) {
			writeBoolNode(mNode_StartSurfaces, false);
		}
		*/
	}

	// Reset client-side layer handshake flags
	mLayerPrepPending = false;
	mLayerSawSweepState = false;
	mLayerPreparedLatched = false;

	if (canWrite) {
		// 1. Return MakeSurface state machine to Idle (0) and clear triggers/interlocks
		writeInt16Node(mNode_Surfaces_Control, 0);
		writeBoolNode(mNode_Layer_Ready, false);
		writeBoolNode(mNode_Source_Ready, false);
		writeBoolNode(mNode_StartSurfaces, false);

		// 2. Assert active-low Stop (FALSE) on Festo FHPP_CTRL drives if reachable
		writeBoolNode(mNode_Source_Stop, false);
		writeBoolNode(mNode_Sink_Stop, false);
		writeBoolNode(mNode_Sweeper_Stop, false);
	}

	// ========== Always log the emergency signal ==========
	log("EMERGENCY STOP signal sent to PLC (Surfaces_Control=0, interlocks cleared, FHPP Stop asserted)");

	return true;
}

bool OPCServerManagerUA::writeCylinderPosition(bool isSource, int position) {
	// ========== Quick state check ==========
	{
		std::scoped_lock lock(mStateMutex);

		if (mConnectionLost || !mIsInitialized) {
			log("OPC UA not initialized - cannot write cylinder position");
			return false;
		}
	}

	// ========== Select appropriate node based on source/sink ==========
	const UA_NodeId& nodeId = isSource ?
		mNode_Marcer_Source_Cylinder_ActualPosition :
		mNode_Marcer_Sink_Cylinder_ActualPosition;

	try {
		if (writeInt32Node(nodeId, position)) {
			log(QString("Cylinder position (%1) written: %2 (NOTE: CODESYS MakeSurface only moves drives inside States 1-4)")
				.arg(isSource ? "Source" : "Sink").arg(position));
			return true;
		}
		return false;
	}
	catch (const std::exception& e) {
		log(QString("ERROR: Exception writing cylinder position (%1): %2")
			.arg(isSource ? "Source" : "Sink").arg(e.what()));
		return false;
	}
}

bool OPCServerManagerUA::writeLayerExecutionComplete(int layerNumber) {
	// ========== Stage 1: Quick state check ==========
	{
		std::scoped_lock lock(mStateMutex);

		if (mConnectionLost || !mIsInitialized) {
			log("?? OPC UA not initialized - cannot notify layer execution complete");
			return false;
		}
	}

	try {
		// PREVIOUS CODE (DISABLED): Targeted non-existent/uninitialized Prepare2Process.* nodes.
		/*
		if (!writeBoolNode(mNode_LaySurface, false)) {
			log(QString("? Failed to signal layer %1 execution complete to PLC (OPC UA)")
				.arg(layerNumber));
			return false;
		}
		if (!writeBoolNode(mNode_LaySurface_Done, false)) {
			log(QString("? Failed to reset LaySurface_Done after layer %1 (OPC UA)")
				.arg(layerNumber));
			return false;
		}
		*/

		// Clear client-side latch so readData() outputs powderSurfaceDone=0 (falling edge)
		// and ProcessController::onOPCDataUpdated() re-arms for the next layer.
		mLayerPrepPending = false;
		mLayerPreparedLatched = false;
		mLayerSawSweepState = false;
		mPendingInitialZStacks.store(0);

		// Defensively ensure MakeSurface.Layer_Ready is FALSE (PLC State 4 also clears it)
		if (!writeBoolNode(mNode_Layer_Ready, false)) {
			log(QString("ERROR: Failed to clear Layer_Ready after layer %1 (OPC UA)")
				.arg(layerNumber));
			return false;
		}

		log(QString("Layer %1 execution complete -> Layer_Ready=FALSE, latch cleared (ready for next layer)")
			.arg(layerNumber));

		return true;
	}
	catch (const std::exception& e) {
		log(QString("ERROR: Exception while signaling layer %1 execution complete: %2")
			.arg(layerNumber).arg(e.what()));
		return false;
	}
}

// ============================================================================
// Internal Cleanup & Error Handling
// ============================================================================

void OPCServerManagerUA::clearAllNodeIds() {
	// ========== Clear all allocated UA_NodeId structs =========
	// 
	// Note: These are allocated by UA_NODEID_STRING_ALLOC in createNodeId()
	// which allocates the identifier string internally.
	// UA_NodeId_clear() frees that allocated string.
	//
	// Called from destructor with mStateMutex held.

	// MakeSurface nodes
	UA_NodeId_clear(&mNode_Z_Stacks);
	// UA_NodeId_clear(&mNode_layersMax); // Redundant alias (commented out)
	UA_NodeId_clear(&mNode_delta_Source);
	UA_NodeId_clear(&mNode_delta_Sink);
	UA_NodeId_clear(&mNode_Surfaces_Control);
	UA_NodeId_clear(&mNode_Source_Ready);
	UA_NodeId_clear(&mNode_Layer_Ready);
	UA_NodeId_clear(&mNode_SurfaceStepFlag);
	// UA_NodeId_clear(&mNode_MakeSurface_Done); // Does not exist in CODESYS
	UA_NodeId_clear(&mNode_Marcer_Source_Cylinder_ActualPosition);
	UA_NodeId_clear(&mNode_Marcer_Sink_Cylinder_ActualPosition);

	// GVL nodes
	UA_NodeId_clear(&mNode_StartSurfaces);
	// UA_NodeId_clear(&mNode_g_Marcer_Source_Cylinder_ActualPosition); // Does not exist in CODESYS
	// UA_NodeId_clear(&mNode_g_Marcer_Sink_Cylinder_ActualPosition);   // Does not exist in CODESYS

	// Optional GVL FHPP_CTRL sub-member nodes
	UA_NodeId_clear(&mNode_Live_Source_ActualPosition);
	UA_NodeId_clear(&mNode_Live_Sink_ActualPosition);
	mLiveSourcePosSupported.store(false);
	mLiveSinkPosSupported.store(false);
	mHomingNodesSupported.store(false);

	UA_NodeId_clear(&mNode_Source_HomingValid);
	UA_NodeId_clear(&mNode_Sink_HomingValid);
	UA_NodeId_clear(&mNode_Sweeper_HomingValid);
	UA_NodeId_clear(&mNode_Source_Stop);
	UA_NodeId_clear(&mNode_Sink_Stop);
	UA_NodeId_clear(&mNode_Sweeper_Stop);
	UA_NodeId_clear(&mNode_Source_EnableDrive);
	UA_NodeId_clear(&mNode_Sink_EnableDrive);
	UA_NodeId_clear(&mNode_Sweeper_EnableDrive);
	UA_NodeId_clear(&mNode_Source_Fault);
	UA_NodeId_clear(&mNode_Sink_Fault);
	UA_NodeId_clear(&mNode_Sweeper_Fault);
	UA_NodeId_clear(&mNode_Source_ResetFault);
	UA_NodeId_clear(&mNode_Sink_ResetFault);
	UA_NodeId_clear(&mNode_Sweeper_ResetFault);
	UA_NodeId_clear(&mNode_Source_StartTask);
	UA_NodeId_clear(&mNode_Sink_StartTask);
	UA_NodeId_clear(&mNode_Sweeper_StartTask);

	// Prepare2Process nodes (DISABLED)
	// UA_NodeId_clear(&mNode_LaySurface);
	// UA_NodeId_clear(&mNode_LaySurface_Done);
	// UA_NodeId_clear(&mNode_Step_Sink);
	// UA_NodeId_clear(&mNode_Step_Source);
	// UA_NodeId_clear(&mNode_Lay_Stacks);

	// StartUpSequence nodes
	UA_NodeId_clear(&mNode_StartUp);
	// UA_NodeId_clear(&mNode_StartUp_Done); // Does not exist in CODESYS

	// Readback nodes (REDUNDANT - commented out)
	// UA_NodeId_clear(&mNode_Marcer_Source_Cylinder_ActualPosition_Read);
	// UA_NodeId_clear(&mNode_Marcer_Sink_Cylinder_ActualPosition_Read);
	// UA_NodeId_clear(&mNode_MakeSurface_Done_Read);
	// UA_NodeId_clear(&mNode_StartUp_Done_Read);
	// UA_NodeId_clear(&mNode_g_Marcer_Source_Cylinder_ActualPosition_Read);
	// UA_NodeId_clear(&mNode_g_Marcer_Sink_Cylinder_ActualPosition_Read);
	// UA_NodeId_clear(&mNode_LaySurface_Done_Read);

	log("All OPC UA node IDs cleared");
}

void OPCServerManagerUA::handleConnectionLoss(const QString& reason) {
	// ========== Detect and handle connection loss =========
	// 
	// Called when UA_StatusCode indicates connection error.
	// Sets mConnectionLost flag to fail all future I/O operations.
	// Emits connectionLost() signal exactly once per loss event.
	//
	// Thread-safe: Manages its own locking.

	bool shouldEmitSignal = false;
	{
		std::scoped_lock lock(mStateMutex);

		// ========== Only emit signal on first detection =========
		if (!mConnectionLost) {
			mConnectionLost = true;
			mIsInitialized = false;
			shouldEmitSignal = true;
		}
	}
	// mStateMutex released here

	// ========== Log and emit signal OUTSIDE locks ==========
	log(QString("ERROR: OPC UA Connection Lost: %1").arg(reason));

	if (shouldEmitSignal) {
		// Qt signal - safe to emit here (outside mutex)
		emit connectionLost();
	}
}

// UNUSED simulator worker thread - commented out (mLayerPrepRequested was never triggered)
/*
void OPCServerManagerUA::layerPreparationWorker() {
	while (!mStopWorker) {
		std::unique_lock<std::mutex> lock(mLayerPrepMutex);
		mLayerPrepCv.wait(lock, [this] { return mLayerPrepRequested || mStopWorker; });

		if (mStopWorker) {
			break;
		}

		if (mLayerPrepRequested) {
			log("OPC UA Sim: Layer preparation started (5-second delay)...");
			std::this_thread::sleep_for(std::chrono::seconds(5));
			log("OPC UA Sim: Layer preparation finished.");

			// Simulate the server setting LaySurface_Done to true
			// In a real scenario, we would read this value. Here we just log it.
			log("OPC UA Sim: Setting LaySurface_Done = TRUE (simulated)");

			mLayerPrepRequested = false;
		}
	}
	log("OPC UA layer preparation worker thread stopped.");
}
*/

void OPCServerManagerUA::startPolling(int intervalMs) {
	if (intervalMs < 50) {
		intervalMs = 50;
	}
	mPollIntervalMs.store(intervalMs);

	if (!isInitialized()) {
		return;
	}

	std::lock_guard<std::mutex> lock(mPollMutex);
	if (mPollingActive.load() && mPollThread.joinable()) {
		return;
	}

	// Clean up a previously exited thread if still joinable
	if (mPollThread.joinable()) {
		mPollThread.join();
	}

	mPollingActive.store(true);
	mPollThread = std::thread(&OPCServerManagerUA::pollingWorkerLoop, this);
}

void OPCServerManagerUA::stopPolling() {
	std::thread threadToJoin;
	{
		std::lock_guard<std::mutex> lock(mPollMutex);
		mPollingActive.store(false);
		if (mPollThread.joinable() && mPollThread.get_id() != std::this_thread::get_id()) {
			threadToJoin = std::move(mPollThread);
		}
	}
	mPollCv.notify_all();

	if (threadToJoin.joinable()) {
		threadToJoin.join();
	}
}

bool OPCServerManagerUA::isPolling() const {
	return mPollingActive.load();
}

void OPCServerManagerUA::pollingWorkerLoop() {
	while (mPollingActive.load()) {
		if (!isInitialized()) {
			mPollingActive.store(false);
			break;
		}

		OPCData data;
		readData(data);

		std::unique_lock<std::mutex> lk(mPollMutex);
		mPollCv.wait_for(lk, std::chrono::milliseconds(mPollIntervalMs.load()), [this] {
			return !mPollingActive.load();
		});
	}
}

void OPCServerManagerUA::stop() {
	// Stop background polling thread BEFORE disconnecting mClient
	stopPolling();

	bool wasInitialized = false;

	{
		// Only protect state access
		std::scoped_lock lock(mStateMutex);
		wasInitialized = mIsInitialized;
		mIsInitialized = false;
	}

	if (!wasInitialized) {
		log("OPC UA connection already stopped");
		return;
	}

	log("Stopping OPC UA connection...");

	// Disconnect while holding both mutexes so no active UA_Client_* call races with mClient.reset()
	{
		std::scoped_lock lock(mUaCallMutex, mStateMutex);
		disconnectFromServer();
		mConnectionLost = false;  // intentional shutdown
	}

	// Reset handshake tracking flags
	mLayerPrepPending = false;
	mLayerSawSweepState = false;
	mLayerPreparedLatched = false;
	mStartUpRequested = false;

	// UNUSED simulator thread stop - commented out
	/*
	{
		std::lock_guard<std::mutex> lock(mLayerPrepMutex);
		mStopWorker = true;
	}
	mLayerPrepCv.notify_one();
	*/
	// Note: We don't join here to avoid blocking if stop() is called from the GUI thread.
	// The destructor will handle the final join.

	log("OPC UA connection stopped successfully");
}

QStringList OPCServerManagerUA::browseChildNodes(const QString& parentNodeIdStr) {
	QStringList children;
	UA_NodeId parentNode = createNodeId(parentNodeIdStr);

	UA_BrowseRequest bReq;
	UA_BrowseRequest_init(&bReq);
	bReq.requestedMaxReferencesPerNode = 200;
	bReq.nodesToBrowse = (UA_BrowseDescription*)UA_Array_new(1, &UA_TYPES[UA_TYPES_BROWSEDESCRIPTION]);
	bReq.nodesToBrowseSize = 1;
	UA_NodeId_copy(&parentNode, &bReq.nodesToBrowse[0].nodeId);
	bReq.nodesToBrowse[0].resultMask = UA_BROWSERESULTMASK_ALL;
	bReq.nodesToBrowse[0].browseDirection = UA_BROWSEDIRECTION_FORWARD;
	bReq.nodesToBrowse[0].referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);
	bReq.nodesToBrowse[0].includeSubtypes = true;

	UA_BrowseResponse bResp;
	UA_BrowseResponse_init(&bResp);
	bool browsed = false;
	{
		std::scoped_lock lock(mUaCallMutex, mStateMutex);
		if (!mConnectionLost && mClient && mIsInitialized) {
			bResp = UA_Client_Service_browse(mClient.get(), bReq);
			browsed = true;
		}
	}

	if (browsed && bResp.responseHeader.serviceResult == UA_STATUSCODE_GOOD) {
		for (size_t i = 0; i < bResp.resultsSize; ++i) {
			if (bResp.results[i].statusCode != UA_STATUSCODE_GOOD) continue;
			for (size_t j = 0; j < bResp.results[i].referencesSize; ++j) {
				UA_ReferenceDescription* ref = &bResp.results[i].references[j];
				if (ref->nodeId.nodeId.identifierType == UA_NODEIDTYPE_STRING &&
					ref->nodeId.nodeId.identifier.string.data) {
					children.append(QString::fromUtf8(
						reinterpret_cast<const char*>(ref->nodeId.nodeId.identifier.string.data),
						static_cast<int>(ref->nodeId.nodeId.identifier.string.length)));
				}
			}
		}
	}

	UA_NodeId_clear(&parentNode);
	UA_BrowseRequest_clear(&bReq);
	if (browsed) {
		UA_BrowseResponse_clear(&bResp);
	}
	return children;
}

void OPCServerManagerUA::checkAndPrepareDrivesForMotion() {
	struct AxisNodes {
		const char* name;
		const UA_NodeId& stop;
		const UA_NodeId& enable;
		const UA_NodeId& homed;
		const UA_NodeId& fault;
		const UA_NodeId& resetFault;
		const UA_NodeId& startTask;
	};

	const AxisNodes axes[3] = {
		{"Source", mNode_Source_Stop, mNode_Source_EnableDrive, mNode_Source_HomingValid, mNode_Source_Fault, mNode_Source_ResetFault, mNode_Source_StartTask},
		{"Sink", mNode_Sink_Stop, mNode_Sink_EnableDrive, mNode_Sink_HomingValid, mNode_Sink_Fault, mNode_Sink_ResetFault, mNode_Sink_StartTask},
		{"Sweeper", mNode_Sweeper_Stop, mNode_Sweeper_EnableDrive, mNode_Sweeper_HomingValid, mNode_Sweeper_Fault, mNode_Sweeper_ResetFault, mNode_Sweeper_StartTask}
	};

	QStringList statusParts;
	bool anyRecovered = false;

	for (const auto& ax : axes) {
		bool stopVal = true, enVal = true, homedVal = true, faultVal = false, startVal = false;
		const bool stopOk = readBoolNode(ax.stop, stopVal, false);
		const bool enOk = readBoolNode(ax.enable, enVal, false);
		const bool homedOk = readBoolNode(ax.homed, homedVal, false);
		const bool faultOk = readBoolNode(ax.fault, faultVal, false);
		const bool startOk = readBoolNode(ax.startTask, startVal, false);

		if (stopOk || enOk || homedOk || faultOk) {
			statusParts.append(QString("%1[Stop=%2,En=%3,Homed=%4,Fault=%5,StartTask=%6]")
				.arg(ax.name)
				.arg(stopOk ? QString::number(stopVal) : "?")
				.arg(enOk ? QString::number(enVal) : "?")
				.arg(homedOk ? QString::number(homedVal) : "?")
				.arg(faultOk ? QString::number(faultVal) : "?")
				.arg(startOk ? QString::number(startVal) : "?"));
		}

		// 1. Release active-low Stop=FALSE left over from a prior software Emergency Stop
		if (stopOk && !stopVal) {
			log(QString("Drive %1 had active-low Stop=FALSE (latched from E-Stop) -> releasing Stop=TRUE").arg(ax.name));
			if (startOk && startVal) {
				writeBoolNode(ax.startTask, false, false);
			}
			writeBoolNode(ax.stop, true, false);
			anyRecovered = true;
		}

		// 2. Ensure drive power stage is enabled
		if (enOk && !enVal) {
			log(QString("Drive %1 had EnableDrive=FALSE -> setting EnableDrive=TRUE").arg(ax.name));
			writeBoolNode(ax.enable, true, false);
			anyRecovered = true;
		}

		// 3. Clear any latched drive fault via ResetFault rising edge
		if (faultOk && faultVal) {
			log(QString("WARNING: Drive %1 has Fault=TRUE -> pulsing ResetFault").arg(ax.name));
			writeBoolNode(ax.resetFault, false, false);
			QThread::msleep(50);
			writeBoolNode(ax.resetFault, true, false);
			QThread::msleep(100);
			writeBoolNode(ax.resetFault, false, false);
			anyRecovered = true;
		}

		// 4. Warn explicitly if axis is not homed
		if (homedOk && !homedVal) {
			log(QString("WARNING: Drive %1 reports HomingValid=FALSE! Click 'Machine Start Up' to home axes before running MakeSurface.")
				.arg(ax.name));
		}
	}

	if (!statusParts.isEmpty()) {
		log("Festo FHPP_CTRL status: " + statusParts.join(" | "));
	}
	if (anyRecovered) {
		QThread::msleep(150);
	}
}

void OPCServerManagerUA::probeOptionalNodes() {
	// 1. Probe live Festo FHPP_CTRL ActualPosition nodes on GVL cylinder instances
	const QStringList sourceCandidates = {
		"|var|CECC-D.Application.GVL.Marcer_Source_Cylinder.ActualPosition",
		"|var|CECC-D.Application.GVL.Marcer_Source_Cylinder.diActualPosition",
		"|var|CECC-D.Application.GVL.Marcer_Source_Cylinder.rActualPosition",
		"|var|CECC-D.Application.GVL.g_Marcer_Source_Cylinder_ActualPosition"
	};
	const QStringList sinkCandidates = {
		"|var|CECC-D.Application.GVL.Marcer_Sink_Cylinder.ActualPosition",
		"|var|CECC-D.Application.GVL.Marcer_Sink_Cylinder.diActualPosition",
		"|var|CECC-D.Application.GVL.Marcer_Sink_Cylinder.rActualPosition",
		"|var|CECC-D.Application.GVL.g_Marcer_Sink_Cylinder_ActualPosition"
	};

	auto tryBindLiveNode = [this](const QStringList& candidates, UA_NodeId& targetNode, const QString& label) -> bool {
		for (const QString& id : candidates) {
			UA_NodeId candidate = createNodeId(id);
			int val = 0;
			if (readInt32Node(candidate, val, false)) {
				UA_NodeId_clear(&targetNode);
				targetNode = candidate; // transfer ownership
				log(QString("Live %1 position node bound: %2 (initial=%3)").arg(label, id).arg(val));
				return true;
			}
			UA_NodeId_clear(&candidate);
		}
		return false;
	};

	bool srcBound = tryBindLiveNode(sourceCandidates, mNode_Live_Source_ActualPosition, "Source");
	bool sinkBound = tryBindLiveNode(sinkCandidates, mNode_Live_Sink_ActualPosition, "Sink");

	// If direct candidates were not found, browse GVL.Marcer_Source_Cylinder / Sink_Cylinder once
	if (!srcBound) {
		const QStringList srcChildren = browseChildNodes("|var|CECC-D.Application.GVL.Marcer_Source_Cylinder");
		for (const QString& childId : srcChildren) {
			if (childId.contains("ActualPos", Qt::CaseInsensitive) || childId.contains("ActPos", Qt::CaseInsensitive)) {
				if (tryBindLiveNode({childId}, mNode_Live_Source_ActualPosition, "Source")) {
					srcBound = true;
					break;
				}
			}
		}
		if (!srcBound) {
			if (!srcChildren.isEmpty()) {
				log(QString("NOTE: GVL.Marcer_Source_Cylinder does not export ActualPosition (exported sub-nodes: %1). Using MakeSurface snapshot.")
					.arg(srcChildren.join(", ")));
			} else {
				log("NOTE: GVL.Marcer_Source_Cylinder.ActualPosition is not exported in CODESYS Symbol Configuration; using MakeSurface.Marcer_Source_Cylinder_ActualPosition.");
			}
		}
	}

	if (!sinkBound) {
		const QStringList sinkChildren = browseChildNodes("|var|CECC-D.Application.GVL.Marcer_Sink_Cylinder");
		for (const QString& childId : sinkChildren) {
			if (childId.contains("ActualPos", Qt::CaseInsensitive) || childId.contains("ActPos", Qt::CaseInsensitive)) {
				if (tryBindLiveNode({childId}, mNode_Live_Sink_ActualPosition, "Sink")) {
					sinkBound = true;
					break;
				}
			}
		}
		if (!sinkBound && !srcBound) {
			log("TIP: Enable GVL.Marcer_Source_Cylinder.ActualPosition and GVL.Marcer_Sink_Cylinder.ActualPosition in CODESYS Symbol Configuration for continuous in-motion position feedback.");
		}
	}

	mLiveSourcePosSupported.store(srcBound);
	mLiveSinkPosSupported.store(sinkBound);

	// 2. Probe optional HomingValid nodes once so readData() skips 3 failed reads per cycle if unexported
	bool h1 = false, h2 = false, h3 = false;
	const bool homingOk =
		readBoolNode(mNode_Source_HomingValid, h1, false) &&
		readBoolNode(mNode_Sink_HomingValid, h2, false) &&
		readBoolNode(mNode_Sweeper_HomingValid, h3, false);
	mHomingNodesSupported.store(homingOk);
}

void OPCServerManagerUA::browseAddressSpace() {
	// 1. CRITICAL: Lock the mutex to ensure thread-safe access to mClient
	std::lock_guard<std::mutex> lock(mUaCallMutex);

	if (!mClient) {
		log("Cannot browse: OPC UA client not initialized.");
		return;
	}

	// Start browsing from the Objects folder (standard root for user nodes)
	UA_NodeId startingNode = UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER);

	UA_BrowseRequest bReq;
	UA_BrowseRequest_init(&bReq);
	bReq.requestedMaxReferencesPerNode = 1000; // Increased to catch large folders

	// Allocate memory for the nodes to browse
	bReq.nodesToBrowse = (UA_BrowseDescription*)UA_Array_new(1, &UA_TYPES[UA_TYPES_BROWSEDESCRIPTION]);
	bReq.nodesToBrowseSize = 1;

	// 2. Safely copy the node ID to prevent double-free during cleanup
	UA_NodeId_copy(&startingNode, &bReq.nodesToBrowse[0].nodeId);

	// 3. Explicitly define HOW to browse the tree
	bReq.nodesToBrowse[0].resultMask = UA_BROWSERESULTMASK_ALL;
	bReq.nodesToBrowse[0].browseDirection = UA_BROWSEDIRECTION_FORWARD;
	bReq.nodesToBrowse[0].referenceTypeId = UA_NODEID_NUMERIC(0, UA_NS0ID_HIERARCHICALREFERENCES);
	bReq.nodesToBrowse[0].includeSubtypes = true;

	// Execute the browse request
	UA_BrowseResponse bResp = UA_Client_Service_browse(mClient.get(), bReq);

	// 4. CRITICAL: Verify the server actually processed the request successfully
	if (bResp.responseHeader.serviceResult == UA_STATUSCODE_GOOD) {

		for (size_t i = 0; i < bResp.resultsSize; ++i) {
			// Ensure this specific node's browse result is valid
			if (bResp.results[i].statusCode != UA_STATUSCODE_GOOD) continue;

			for (size_t j = 0; j < bResp.results[i].referencesSize; ++j) {
				UA_ReferenceDescription* ref = &bResp.results[i].references[j];

				QString nodeIdStr;
				if (ref->nodeId.nodeId.identifierType == UA_NODEIDTYPE_STRING) {
					nodeIdStr = QString::fromUtf8((const char*)ref->nodeId.nodeId.identifier.string.data,
						ref->nodeId.nodeId.identifier.string.length);
				}
				else if (ref->nodeId.nodeId.identifierType == UA_NODEIDTYPE_NUMERIC) {
					nodeIdStr = QString("Numeric: %1").arg(ref->nodeId.nodeId.identifier.numeric);
				}
				else {
					nodeIdStr = QString("Other type");
				}

				// Safely extract DisplayName (checking for null pointers)
				QString displayName = "Unknown";
				if (ref->displayName.text.data && ref->displayName.text.length > 0) {
					displayName = QString::fromUtf8((const char*)ref->displayName.text.data,
						ref->displayName.text.length);
				}

				log(QString("[BROWSE] Node: %1 | ns=%2 | idType=%3 | DisplayName=%4")
					.arg(nodeIdStr)
					.arg(ref->nodeId.nodeId.namespaceIndex)
					.arg(ref->nodeId.nodeId.identifierType)
					.arg(displayName));
			}
		}
	}
	else {
		log(QString("Browse request failed with status code: %1").arg(bResp.responseHeader.serviceResult));
	}

	// 5. Clean up allocated memory
	UA_BrowseRequest_clear(&bReq);
	UA_BrowseResponse_clear(&bResp);
}
