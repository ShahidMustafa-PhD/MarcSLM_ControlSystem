#pragma once
// ============================================================================
// SimViewport3D.h - Memory-bounded OpenGL 3.3 Core 3D DMLS melting viewport
// ============================================================================
// Hardware-isolated visualization widget: includes ZERO scanner, RTC5, or OPC
// headers. Renders:
//   - Dimensioned Build Plate (bedWidth x bedDepth, mm grid, gas-flow arrow)
//   - Tier 1: Chunked GPU VBO pool for growing 3D part (shaded sintered-metal
//     strata or crisp outer-perimeter wireframe, capped at 128 MB VRAM)
//   - Tier 2: Active melting layer at full vector fidelity + hot trail +
//     constant-screen-size glowing red laser dot
// ============================================================================

#include <QMatrix4x4>
#include <QOpenGLFunctions_3_3_Core>
#include <QOpenGLShaderProgram>
#include <QOpenGLWidget>
#include <QPoint>
#include <QVector3D>

#include <cstdint>
#include <memory>
#include <vector>

#include "controllers/simplaybackcontroller.h"

class SimViewport3D : public QOpenGLWidget, protected QOpenGLFunctions_3_3_Core {
    Q_OBJECT

public:
    enum class GrowthRenderMode {
        ShadedStrata = 0,
        PerimeterWireframe = 1
    };

    static constexpr std::size_t MAX_TIER1_VRAM_BYTES = 128ull * 1024ull * 1024ull;

    explicit SimViewport3D(QWidget* parent = nullptr);
    ~SimViewport3D() override;

    SimViewport3D(const SimViewport3D&) = delete;
    SimViewport3D& operator=(const SimViewport3D&) = delete;

    // Scene data updates (called on GUI thread)
    void setBuildPlateConfig(float bedWidthMm, float bedDepthMm, float gasFlowAngleDeg);
    void clearTier1Geometry();
    void appendTier1StrataBatch(const std::vector<sim::Tier1LayerStrata>& batch);
    void setActiveLayer(std::shared_ptr<const sim::CompiledLayerPlayback> layer);
    void updateFrameState(const sim::SimFrameRenderState& state);
    void clearAllScene();

    // Visualization toggles
    void setShowLaserDot(bool show);
    void setShowJumpPaths(bool show);
    void setShowSupports(bool show);
    void setShowGrowing3DPart(bool show);
    void setShowUnmeltedGhost(bool show);
    void setGrowthRenderMode(GrowthRenderMode mode);
    void setThermalVisibilityMask(uint32_t mask);

    bool showLaserDot() const noexcept { return m_showLaserDot; }
    bool showJumpPaths() const noexcept { return m_showJumpPaths; }
    bool showSupports() const noexcept { return m_showSupports; }
    bool showGrowing3DPart() const noexcept { return m_showGrowing3DPart; }
    bool showUnmeltedGhost() const noexcept { return m_showUnmeltedGhost; }
    GrowthRenderMode growthRenderMode() const noexcept { return m_growthMode; }

    // Camera presets
    void setViewIsometric();
    void setViewTop();
    void setViewFront();
    void setViewSide();
    void fitToBuildPlate();
    void resetCamera();

signals:
    void viewportLayoutResized(int width, int height);

protected:
    void initializeGL() override;
    void resizeGL(int w, int h) override;
    void paintGL() override;

    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    struct GpuLineChunk {
        GLuint vao = 0;
        GLuint vbo = 0;
        uint32_t count = 0;
        uint32_t capacity = 0;
    };

    struct GpuStrataChunk {
        GLuint vao = 0;
        GLuint vbo = 0;
        uint32_t count = 0;
        uint32_t capacity = 0;
    };

    void cleanupGL();
    bool compileShaders();
    void rebuildBuildPlateBuffer();
    void rebuildTriadBuffer();
    void uploadActiveLayerBuffers();
    void flushPendingTier1ToGpu();
    void appendWireVerticesToChunks(const std::vector<sim::SimLineVertex>& verts);
    void appendQuadVerticesToChunks(const std::vector<sim::SimStrataVertex>& verts);

    QMatrix4x4 computeViewMatrix() const;
    QMatrix4x4 computeProjMatrix(float aspect) const;
    QVector3D cameraEyePosition() const;
    void drawOrientationTriad();

    bool m_glReady = false;

    // Shader programs
    std::unique_ptr<QOpenGLShaderProgram> m_bgShader;
    std::unique_ptr<QOpenGLShaderProgram> m_lineShader;
    std::unique_ptr<QOpenGLShaderProgram> m_strataShader;
    std::unique_ptr<QOpenGLShaderProgram> m_spotShader;

    GLuint m_emptyVao = 0;

    // Static scene buffers (Build plate + grid + gas flow arrow, XYZ triad)
    GLuint m_plateFillVao = 0;
    GLuint m_plateFillVbo = 0;
    uint32_t m_plateFillVertCount = 0;

    GLuint m_plateLinesVao = 0;
    GLuint m_plateLinesVbo = 0;
    uint32_t m_plateLinesVertCount = 0;

    GLuint m_triadVao = 0;
    GLuint m_triadVbo = 0;
    uint32_t m_triadVertCount = 0;

    // Tier-1 chunked GPU VBO pools (Growing 3D part)
    std::vector<GpuLineChunk> m_tier1WireChunks;
    std::vector<GpuStrataChunk> m_tier1QuadChunks;
    std::vector<sim::Tier1LayerStrata> m_pendingTier1Strata;
    std::size_t m_tier1GpuBytes = 0;
    bool m_tier1ClearPending = false;

    // Tier-2 active layer GPU buffers
    GLuint m_activeMarkVao = 0;
    GLuint m_activeMarkVbo = 0;
    uint32_t m_activeMarkTotalVerts = 0;

    GLuint m_activeJumpVao = 0;
    GLuint m_activeJumpVbo = 0;
    uint32_t m_activeJumpTotalVerts = 0;

    // Dynamic per-frame scratch line VBO (partial vector + fading hot trail + recoater bar)
    GLuint m_dynamicLinesVao = 0;
    GLuint m_dynamicLinesVbo = 0;
    uint32_t m_dynamicLinesCap = 256;

    std::shared_ptr<const sim::CompiledLayerPlayback> m_activeLayer;
    bool m_activeLayerUploadPending = false;
    sim::SimFrameRenderState m_frameState{};

    // Build plate geometry
    float m_bedWidthMm = 200.0f;
    float m_bedDepthMm = 200.0f;
    float m_gasFlowAngleDeg = 90.0f;
    bool m_plateDirty = true;

    // Visualization options
    bool m_showLaserDot = true;
    bool m_showJumpPaths = false;
    bool m_showSupports = true;
    bool m_showGrowing3DPart = true;
    bool m_showUnmeltedGhost = true;
    GrowthRenderMode m_growthMode = GrowthRenderMode::ShadedStrata;
    uint32_t m_thermalMask = 0x003FFFFFu; // bits 0..21

    // Turntable CAD camera state
    QVector3D m_camTarget{0.0f, 0.0f, 10.0f};
    float m_camDistance = 290.0f;
    float m_camYawDeg = -42.0f;
    float m_camPitchDeg = 34.0f;
    bool m_topOrthoMode = false;

    Qt::MouseButton m_dragButton = Qt::NoButton;
    bool m_panActive = false;
    QPoint m_lastMousePos;
};
