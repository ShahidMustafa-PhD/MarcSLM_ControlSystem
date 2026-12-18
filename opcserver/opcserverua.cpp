#include "opcserverua.h"

#include <QThread>
#include <cstring>
#include <chrono>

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

		log("OPC UA Server initialized successfully");
		log("========== OPC UA Initialization COMPLETE ==========");
		mIsInitialized = true;

		return true;
	}
	catch (const std::exception& e) {
		log(QString("EXCEPTION during OPC UA init: %1").arg(e.what()));
		mIsInitialized = false;
		disconnectFromServer();
		return false;
	}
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

	// Optional FHPP_CTRL sub-member nodes (for homing verification & active-low E-Stop)
	mNode_Source_HomingValid = createNodeId("|var|CECC-D.Application.GVL.Marcer_Source_Cylinder.HomingValid");
	mNode_Sink_HomingValid = createNodeId("|var|CECC-D.Application.GVL.Marcer_Sink_Cylinder.HomingValid");
	mNode_Sweeper_HomingValid = createNodeId("|var|CECC-D.Application.GVL.Marcer_Sweeper.HomingValid");
	mNode_Source_Stop = createNodeId("|var|CECC-D.Application.GVL.Marcer_Source_Cylinder.Stop");
	mNode_Sink_Stop = createNodeId("|var|CECC-D.Application.GVL.Marcer_Sink_Cylinder.Stop");
	mNode_Sweeper_Stop = createNodeId("|var|CECC-D.Application.GVL.Marcer_Sweeper.Stop");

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
	else {
		if (logErrors) {
			log(QString("ERROR: Node type mismatch (expected Int32/Int16, got %1)")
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
bool OPCServerManagerUA::writeBoolNode(const UA_NodeId& nodeId, bool value) {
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
			log("OPC UA not initialized - cannot write Bool node");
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
		else {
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

		// Read cylinder positions from MakeSurface
		if (readInt32Node(mNode_Marcer_Source_Cylinder_ActualPosition, tempInt)) {
			data.sourceCylPosition = tempInt;
			data.g_sourceCylPosition = tempInt; // Mirror: GVL.g_Marcer_Source_Cylinder_ActualPosition does not exist in PLC
			cylReadOk = true;
		}
		else {
			coreSuccess = false;
		}

		if (readInt32Node(mNode_Marcer_Sink_Cylinder_ActualPosition, tempInt)) {
			data.sinkCylPosition = tempInt;
			data.g_sinkCylPosition = tempInt;   // Mirror: GVL.g_Marcer_Sink_Cylinder_ActualPosition does not exist in PLC
			cylReadOk = true;
		}
		else {
			coreSuccess = false;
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

		// Optional: verify homing directly via GVL FHPP_CTRL sub-members (do not fail readData if unavailable)
		bool srcHomed = false, sinkHomed = false, sweeperHomed = false;
		bool homingReadable =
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
			// Derive Ready2Powder: PLC is parked in State 3 waiting for Layer_Ready (or State 0 after completing init)
			data.ready2Powder = (surfacesControl == 3) ? 1 : 0;

			// Derive powderSurfaceDone rising edge from real MakeSurface sweep completion (States 4/5/6 -> 3 or 0)
			// ProcessController::onOPCDataUpdated watches FALSE -> TRUE to wake ScanStreamingManager
			if (mLayerPrepPending) {
				if (surfacesControl >= 4 && surfacesControl <= 6) {
					mLayerSawSweepState = true;
				}
				if (mLayerSawSweepState && (surfacesControl == 3 || surfacesControl == 0)) {
					mLayerPrepPending = false;
					mLayerSawSweepState = false;
					mLayerPreparedLatched = true;
					log(QString("PLC recoater sweep complete (Surfaces_Control=%1, Z_Stacks=%2)")
						.arg(surfacesControl).arg(data.stacksLeft));
				}
			}
		}
		data.powderSurfaceDone = mLayerPreparedLatched ? 1 : 0;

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

		mLayerPreparedLatched = false;
		mLayerSawSweepState = false;
		mLayerPrepPending = true;

		if (!writeInt32Node(mNode_delta_Source, deltaSource)) {
			mLayerPrepPending = false;
			return false;
		}
		QThread::msleep(OPERATION_SLEEP_MS);

		if (!writeInt32Node(mNode_delta_Sink, deltaSink)) {
			mLayerPrepPending = false;
			return false;
		}
		QThread::msleep(OPERATION_SLEEP_MS);

		int surfacesControl = 0;
		int currentZStacks = 0;
		readInt32Node(mNode_Surfaces_Control, surfacesControl);
		readInt32Node(mNode_Z_Stacks, currentZStacks);

		const int requestedStacks = (layers > 0) ? layers : 1;

		if (surfacesControl == 0) {
			// PLC is idle: start full MakeSurface cycle (0 -> 1 -> 2 -> 3 -> 4 -> 5 -> 6)
			if (!writeInt16Node(mNode_Z_Stacks, static_cast<int16_t>(requestedStacks))) {
				mLayerPrepPending = false;
				return false;
			}
			QThread::msleep(OPERATION_SLEEP_MS);

			if (!writeBoolNode(mNode_Source_Ready, true)) {
				mLayerPrepPending = false;
				return false;
			}
			QThread::msleep(OPERATION_SLEEP_MS);

			if (!writeBoolNode(mNode_Layer_Ready, true)) {
				mLayerPrepPending = false;
				return false;
			}
			QThread::msleep(OPERATION_SLEEP_MS);

			writeBoolNode(mNode_StartSurfaces, false);
			QThread::msleep(100);
			if (!writeBoolNode(mNode_StartSurfaces, true)) {
				mLayerPrepPending = false;
				return false;
			}

			log(QString("Layer requested from idle (Z_Stacks=%1, Delta=%2/%3) - StartSurfaces=TRUE, Source_Ready=TRUE, Layer_Ready=TRUE")
				.arg(requestedStacks).arg(deltaSource).arg(deltaSink));
		}
		else if (surfacesControl == 1 || surfacesControl == 2) {
			// Initial Sink/Source positioning in progress: release State 2 & State 3 interlocks
			if (!writeBoolNode(mNode_Source_Ready, true)) {
				mLayerPrepPending = false;
				return false;
			}
			if (!writeBoolNode(mNode_Layer_Ready, true)) {
				mLayerPrepPending = false;
				return false;
			}
			log(QString("Layer requested while positioning (Surfaces_Control=%1) - Source_Ready=TRUE, Layer_Ready=TRUE")
				.arg(surfacesControl));
		}
		else if (surfacesControl == 3) {
			// Parked at layer boundary: only reload Z_Stacks if exhausted (<=0),
			// otherwise preserve active build countdown so PLC doesn't exit to State 0 after 1 layer.
			if (currentZStacks <= 0) {
				if (!writeInt16Node(mNode_Z_Stacks, static_cast<int16_t>(requestedStacks))) {
					mLayerPrepPending = false;
					return false;
				}
				QThread::msleep(OPERATION_SLEEP_MS);
			}

			if (!writeBoolNode(mNode_Layer_Ready, true)) {
				mLayerPrepPending = false;
				return false;
			}
			log(QString("Next layer triggered at State 3 (Z_Stacks=%1, Delta=%2/%3) - Layer_Ready=TRUE")
				.arg(currentZStacks > 0 ? currentZStacks : requestedStacks).arg(deltaSource).arg(deltaSink));
		}
		else {
			// Already sweeping (States 4, 5, or 6)
			mLayerSawSweepState = true;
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
		mLayerPreparedLatched = false;
		mLayerPrepPending = false;
		mLayerSawSweepState = false;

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
	UA_NodeId_clear(&mNode_Source_HomingValid);
	UA_NodeId_clear(&mNode_Sink_HomingValid);
	UA_NodeId_clear(&mNode_Sweeper_HomingValid);
	UA_NodeId_clear(&mNode_Source_Stop);
	UA_NodeId_clear(&mNode_Sink_Stop);
	UA_NodeId_clear(&mNode_Sweeper_Stop);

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
