#include "SimViewport3D.h"

#include <QMouseEvent>
#include <QOpenGLContext>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "io/thermalsegmentpalette.h"

namespace {

constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
constexpr uint32_t kWireChunkCapacity = 65536u;   // ~1.31 MB per chunk
constexpr uint32_t kStrataChunkCapacity = 65536u; // ~2.09 MB per chunk

const char* kBgVertSrc = R"(#version 330 core
out vec2 vUv;
void main() {
    vec2 pos = vec2((gl_VertexID == 1) ? 3.0 : -1.0,
                    (gl_VertexID == 2) ? 3.0 : -1.0);
    vUv = 0.5 * (pos + 1.0);
    gl_Position = vec4(pos, 0.999, 1.0);
}
)";

const char* kBgFragSrc = R"(#version 330 core
in vec2 vUv;
out vec4 FragColor;
void main() {
    vec3 bot = vec3(0.067, 0.086, 0.125); // #111620
    vec3 top = vec3(0.118, 0.153, 0.208); // #1E2735
    vec3 col = mix(bot, top, clamp(vUv.y, 0.0, 1.0));
    FragColor = vec4(col, 1.0);
}
)";

const char* kLineVertSrc = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aColor;
layout(location = 2) in uint aFlags;

uniform mat4 uMvp;
uniform uint uVisibleMask;
uniform uint uHideSupports;

out vec4 vColor;
flat out int vDiscard;

void main() {
    vDiscard = 0;
    if (aFlags != 0u) {
        if (uHideSupports != 0u && ((aFlags & (1u << 25u)) != 0u)) {
            vDiscard = 1;
        }
        uint segBits = aFlags & 0x01FFFFFFu;
        if (segBits != 0u && ((segBits & uVisibleMask) == 0u)) {
            vDiscard = 1;
        }
    }
    vColor = aColor;
    gl_Position = uMvp * vec4(aPos, 1.0);
}
)";

const char* kLineFragSrc = R"(#version 330 core
in vec4 vColor;
flat in int vDiscard;

uniform float uAlphaScale;
uniform float uUseOverride;
uniform vec4 uOverrideColor;

out vec4 FragColor;

void main() {
    if (vDiscard != 0) {
        discard;
    }
    vec4 base = mix(vColor, uOverrideColor, uUseOverride);
    FragColor = vec4(base.rgb, base.a * uAlphaScale);
}
)";

const char* kStrataVertSrc = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec4 aColor;
layout(location = 3) in uint aFlags;

uniform mat4 uMvp;
uniform uint uVisibleMask;
uniform uint uHideSupports;

out vec3 vWorldPos;
out vec3 vNormal;
out vec4 vColor;
flat out int vDiscard;

void main() {
    vDiscard = 0;
    if (aFlags != 0u) {
        if (uHideSupports != 0u && ((aFlags & (1u << 25u)) != 0u)) {
            vDiscard = 1;
        }
        uint segBits = aFlags & 0x003FFFFFu;
        if (segBits != 0u && ((segBits & uVisibleMask) == 0u)) {
            vDiscard = 1;
        }
    }
    vWorldPos = aPos;
    vNormal = aNormal;
    vColor = aColor;
    gl_Position = uMvp * vec4(aPos, 1.0);
}
)";

const char* kStrataFragSrc = R"(#version 330 core
in vec3 vWorldPos;
in vec3 vNormal;
in vec4 vColor;
flat in int vDiscard;

uniform vec3 uCamEye;

out vec4 FragColor;

void main() {
    if (vDiscard != 0) {
        discard;
    }
    vec3 N = normalize(vNormal);
    if (!gl_FrontFacing) {
        N = -N;
    }
    vec3 L1 = normalize(vec3(-0.48, -0.62, 0.62));
    vec3 L2 = normalize(vec3( 0.65,  0.42, 0.63));
    vec3 V  = normalize(uCamEye - vWorldPos);
    vec3 H1 = normalize(L1 + V);

    float diff1 = max(dot(N, L1), 0.0);
    float diff2 = max(dot(N, L2), 0.0) * 0.42;
    float spec  = pow(max(dot(N, H1), 0.0), 28.0) * 0.28;

    // Subtle DMLS layer-band metallic micro-sheen
    float strataBand = 0.95 + 0.05 * sin(vWorldPos.z * 75.0);
    vec3 lit = vColor.rgb * strataBand * (0.34 + 0.62 * diff1 + diff2) + vec3(spec);
    FragColor = vec4(clamp(lit, 0.0, 1.0), vColor.a);
}
)";

const char* kSpotVertSrc = R"(#version 330 core
uniform mat4 uMvp;
uniform vec3 uSpotWorld;
uniform vec2 uViewportPx;
uniform float uRadiusPx;

out vec2 vLocal;

void main() {
    vec2 corners[4] = vec2[4](
        vec2(-1.0, -1.0),
        vec2( 1.0, -1.0),
        vec2(-1.0,  1.0),
        vec2( 1.0,  1.0)
    );
    vec2 c = corners[gl_VertexID];
    vLocal = c;

    vec4 clip = uMvp * vec4(uSpotWorld, 1.0);
    if (clip.w <= 0.0001) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        return;
    }
    vec2 ndcOffset = (c * uRadiusPx * 2.0) / max(uViewportPx, vec2(1.0));
    clip.xy += ndcOffset * clip.w;
    // Slight depth bias so laser dot always sits crisply on top of active scan track
    clip.z -= 0.0008 * clip.w;
    gl_Position = clip;
}
)";

const char* kSpotFragSrc = R"(#version 330 core
in vec2 vLocal;
uniform int uIsLasing;
uniform int uIsPoint;
out vec4 FragColor;

void main() {
    float r = length(vLocal);
    if (r > 1.0) {
        discard;
    }

    if (uIsLasing != 0) {
        // Crisp luminous crimson-red laser focus spot + thermal halo ring
        float core = 1.0 - smoothstep(0.0, uIsPoint != 0 ? 0.36 : 0.28, r);
        float mid  = 1.0 - smoothstep(0.20, 0.56, r);
        float halo = exp(-r * r * 3.8) * (1.0 - smoothstep(0.75, 1.0, r));

        vec3 col = vec3(1.0, 0.24, 0.08) * halo
                 + vec3(0.96, 0.10, 0.12) * mid
                 + vec3(1.0, 0.88, 0.86) * (core * 0.72);
        float alpha = clamp(core + mid * 0.88 + halo * 0.62, 0.0, 1.0);
        FragColor = vec4(clamp(col, 0.0, 1.0), alpha);
    } else {
        // Laser-OFF jump move: extinguished red dot, subtle hollow cyan-gray reticle
        float ring = smoothstep(0.36, 0.43, r) * (1.0 - smoothstep(0.49, 0.56, r));
        float tick = (min(abs(vLocal.x), abs(vLocal.y)) < 0.07 && r > 0.22 && r < 0.78) ? 0.75 : 0.0;
        float alpha = clamp(max(ring * 0.80, tick * 0.65), 0.0, 1.0);
        if (alpha < 0.02) discard;
        FragColor = vec4(0.56, 0.78, 0.96, alpha);
    }
}
)";

} // namespace

SimViewport3D::SimViewport3D(QWidget* parent)
    : QOpenGLWidget(parent) {
    setMinimumSize(360, 240);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
}

SimViewport3D::~SimViewport3D() {
    cleanupGL();
}

void SimViewport3D::cleanupGL() {
    if (!context()) return;
    makeCurrent();
    if (m_glReady) {
        auto destroyLineChunks = [this](std::vector<GpuLineChunk>& chunks) {
            for (auto& c : chunks) {
                if (c.vbo) glDeleteBuffers(1, &c.vbo);
                if (c.vao) glDeleteVertexArrays(1, &c.vao);
            }
            chunks.clear();
        };
        auto destroyStrataChunks = [this](std::vector<GpuStrataChunk>& chunks) {
            for (auto& c : chunks) {
                if (c.vbo) glDeleteBuffers(1, &c.vbo);
                if (c.vao) glDeleteVertexArrays(1, &c.vao);
            }
            chunks.clear();
        };

        destroyLineChunks(m_tier1WireChunks);
        destroyStrataChunks(m_tier1QuadChunks);
        m_tier1GpuBytes = 0;

        const GLuint vbos[] = {
            m_plateFillVbo, m_plateLinesVbo, m_triadVbo,
            m_activeMarkVbo, m_activeJumpVbo, m_dynamicLinesVbo
        };
        for (GLuint b : vbos) {
            if (b) glDeleteBuffers(1, &b);
        }
        const GLuint vaos[] = {
            m_emptyVao, m_plateFillVao, m_plateLinesVao, m_triadVao,
            m_activeMarkVao, m_activeJumpVao, m_dynamicLinesVao
        };
        for (GLuint a : vaos) {
            if (a) glDeleteVertexArrays(1, &a);
        }

        m_plateFillVbo = m_plateLinesVbo = m_triadVbo = 0;
        m_activeMarkVbo = m_activeJumpVbo = m_dynamicLinesVbo = 0;
        m_emptyVao = m_plateFillVao = m_plateLinesVao = m_triadVao = 0;
        m_activeMarkVao = m_activeJumpVao = m_dynamicLinesVao = 0;

        m_bgShader.reset();
        m_lineShader.reset();
        m_strataShader.reset();
        m_spotShader.reset();
        m_glReady = false;
    }
    doneCurrent();
}

bool SimViewport3D::compileShaders() {
    auto buildProg = [this](const char* vs, const char* fs) -> std::unique_ptr<QOpenGLShaderProgram> {
        auto p = std::make_unique<QOpenGLShaderProgram>();
        if (!p->addShaderFromSourceCode(QOpenGLShader::Vertex, vs)) return nullptr;
        if (!p->addShaderFromSourceCode(QOpenGLShader::Fragment, fs)) return nullptr;
        if (!p->link()) return nullptr;
        return p;
    };

    m_bgShader = buildProg(kBgVertSrc, kBgFragSrc);
    m_lineShader = buildProg(kLineVertSrc, kLineFragSrc);
    m_strataShader = buildProg(kStrataVertSrc, kStrataFragSrc);
    m_spotShader = buildProg(kSpotVertSrc, kSpotFragSrc);

    return m_bgShader && m_lineShader && m_strataShader && m_spotShader;
}

void SimViewport3D::initializeGL() {
    connect(context(), &QOpenGLContext::aboutToBeDestroyed, this, &SimViewport3D::cleanupGL, Qt::DirectConnection);

    m_glReady = initializeOpenGLFunctions();
    if (!m_glReady) {
        return;
    }
    if (!compileShaders()) {
        m_glReady = false;
        return;
    }

    glEnable(GL_MULTISAMPLE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glGenVertexArrays(1, &m_emptyVao);

    auto setupLineVaoVbo = [this](GLuint& vao, GLuint& vbo) {
        glGenVertexArrays(1, &vao);
        glGenBuffers(1, &vbo);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(sim::SimLineVertex),
                              reinterpret_cast<const void*>(offsetof(sim::SimLineVertex, x)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(sim::SimLineVertex),
                              reinterpret_cast<const void*>(offsetof(sim::SimLineVertex, rgba)));
        glEnableVertexAttribArray(2);
        glVertexAttribIPointer(2, 1, GL_UNSIGNED_INT, sizeof(sim::SimLineVertex),
                               reinterpret_cast<const void*>(offsetof(sim::SimLineVertex, flagsBits)));
        glBindVertexArray(0);
    };

    setupLineVaoVbo(m_plateFillVao, m_plateFillVbo);
    setupLineVaoVbo(m_plateLinesVao, m_plateLinesVbo);
    setupLineVaoVbo(m_triadVao, m_triadVbo);
    setupLineVaoVbo(m_activeMarkVao, m_activeMarkVbo);
    setupLineVaoVbo(m_activeJumpVao, m_activeJumpVbo);
    setupLineVaoVbo(m_dynamicLinesVao, m_dynamicLinesVbo);

    glBindBuffer(GL_ARRAY_BUFFER, m_dynamicLinesVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(m_dynamicLinesCap * sizeof(sim::SimLineVertex)),
                 nullptr, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    rebuildTriadBuffer();
    rebuildBuildPlateBuffer();

    if (m_activeLayer) {
        m_activeLayerUploadPending = true;
    }
}

void SimViewport3D::resizeGL(int w, int h) {
    emit viewportLayoutResized(w, h);
}

void SimViewport3D::rebuildTriadBuffer() {
    if (!m_glReady) return;
    const uint32_t colX = marc::packRgba(239, 68, 68, 255);
    const uint32_t colY = marc::packRgba(34, 197, 94, 255);
    const uint32_t colZ = marc::packRgba(56, 189, 248, 255);

    const std::vector<sim::SimLineVertex> v = {
        // X axis + letter X
        {0.0f, 0.0f, 0.0f, colX, 0u}, {1.0f, 0.0f, 0.0f, colX, 0u},
        {1.12f, -0.10f, -0.10f, colX, 0u}, {1.28f, 0.10f, 0.10f, colX, 0u},
        {1.12f,  0.10f, -0.10f, colX, 0u}, {1.28f, -0.10f, 0.10f, colX, 0u},
        // Y axis + letter Y
        {0.0f, 0.0f, 0.0f, colY, 0u}, {0.0f, 1.0f, 0.0f, colY, 0u},
        {-0.08f, 1.26f, 0.08f, colY, 0u}, {0.0f, 1.18f, 0.0f, colY, 0u},
        { 0.08f, 1.26f, 0.08f, colY, 0u}, {0.0f, 1.18f, 0.0f, colY, 0u},
        { 0.0f,  1.18f, 0.0f,  colY, 0u}, {0.0f, 1.10f, -0.08f, colY, 0u},
        // Z axis + letter Z
        {0.0f, 0.0f, 0.0f, colZ, 0u}, {0.0f, 0.0f, 1.0f, colZ, 0u},
        {-0.08f, 0.0f, 1.28f, colZ, 0u}, {0.08f, 0.0f, 1.28f, colZ, 0u},
        { 0.08f, 0.0f, 1.28f, colZ, 0u}, {-0.08f, 0.0f, 1.12f, colZ, 0u},
        {-0.08f, 0.0f, 1.12f, colZ, 0u}, {0.08f, 0.0f, 1.12f, colZ, 0u}
    };

    m_triadVertCount = static_cast<uint32_t>(v.size());
    glBindBuffer(GL_ARRAY_BUFFER, m_triadVbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(v.size() * sizeof(sim::SimLineVertex)),
                 v.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void SimViewport3D::rebuildBuildPlateBuffer() {
    if (!m_glReady) return;
    m_plateDirty = false;

    const float hx = 0.5f * (std::max)(20.0f, m_bedWidthMm);
    const float hy = 0.5f * (std::max)(20.0f, m_bedDepthMm);
    const float zPlate = -0.03f;
    const float zGrid = -0.01f;

    // Dark brushed-steel substrate quad (2 triangles)
    const uint32_t c0 = marc::packRgba(26, 34, 48, 235);
    const uint32_t c1 = marc::packRgba(33, 43, 60, 235);
    const std::vector<sim::SimLineVertex> fillVerts = {
        {-hx, -hy, zPlate, c0, 0u}, { hx, -hy, zPlate, c0, 0u}, { hx,  hy, zPlate, c1, 0u},
        {-hx, -hy, zPlate, c0, 0u}, { hx,  hy, zPlate, c1, 0u}, {-hx,  hy, zPlate, c1, 0u}
    };
    m_plateFillVertCount = static_cast<uint32_t>(fillVerts.size());
    glBindBuffer(GL_ARRAY_BUFFER, m_plateFillVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(fillVerts.size() * sizeof(sim::SimLineVertex)),
                 fillVerts.data(), GL_STATIC_DRAW);

    std::vector<sim::SimLineVertex> lines;
    lines.reserve(256);

    const uint32_t colMinor = marc::packRgba(47, 61, 84, 155);
    const uint32_t colMajor = marc::packRgba(76, 98, 132, 210);
    const uint32_t colBorder = marc::packRgba(125, 152, 192, 240);
    const uint32_t colAxisX = marc::packRgba(239, 68, 68, 175);
    const uint32_t colAxisY = marc::packRgba(34, 197, 94, 175);
    const uint32_t colGas = marc::packRgba(56, 189, 248, 225);

    const int maxStepX = static_cast<int>( std::floor(hx / 10.0f) );
    for (int ix = -maxStepX; ix <= maxStepX; ++ix) {
        const float x = static_cast<float>(ix) * 10.0f;
        const uint32_t col = (ix == 0) ? colAxisY : ((ix % 5 == 0) ? colMajor : colMinor);
        lines.push_back({x, -hy, zGrid, col, 0u});
        lines.push_back({x,  hy, zGrid, col, 0u});
    }

    const int maxStepY = static_cast<int>( std::floor(hy / 10.0f) );
    for (int iy = -maxStepY; iy <= maxStepY; ++iy) {
        const float y = static_cast<float>(iy) * 10.0f;
        const uint32_t col = (iy == 0) ? colAxisX : ((iy % 5 == 0) ? colMajor : colMinor);
        lines.push_back({-hx, y, zGrid, col, 0u});
        lines.push_back({ hx, y, zGrid, col, 0u});
    }

    // Build plate outer perimeter frame
    lines.push_back({-hx, -hy, 0.0f, colBorder, 0u}); lines.push_back({ hx, -hy, 0.0f, colBorder, 0u});
    lines.push_back({ hx, -hy, 0.0f, colBorder, 0u}); lines.push_back({ hx,  hy, 0.0f, colBorder, 0u});
    lines.push_back({ hx,  hy, 0.0f, colBorder, 0u}); lines.push_back({-hx,  hy, 0.0f, colBorder, 0u});
    lines.push_back({-hx,  hy, 0.0f, colBorder, 0u}); lines.push_back({-hx, -hy, 0.0f, colBorder, 0u});

    // Inert Argon/Nitrogen gas-flow arrow outside plate edge oriented by m_gasFlowAngleDeg
    const float rad = m_gasFlowAngleDeg * kDegToRad;
    const float dirX = std::cos(rad);
    const float dirY = std::sin(rad);
    const float perpX = -dirY;
    const float perpY = dirX;
    const float distFromCenter = (std::max)(hx, hy) + 14.0f;
    const float cx = -dirX * distFromCenter;
    const float cy = -dirY * distFromCenter;
    const float arrowLen = 20.0f;
    const float sx = cx - dirX * (0.5f * arrowLen);
    const float sy = cy - dirY * (0.5f * arrowLen);
    const float ex = cx + dirX * (0.5f * arrowLen);
    const float ey = cy + dirY * (0.5f * arrowLen);

    lines.push_back({sx, sy, 0.0f, colGas, 0u});
    lines.push_back({ex, ey, 0.0f, colGas, 0u});
    lines.push_back({ex, ey, 0.0f, colGas, 0u});
    lines.push_back({ex - dirX * 5.5f + perpX * 3.5f, ey - dirY * 5.5f + perpY * 3.5f, 0.0f, colGas, 0u});
    lines.push_back({ex, ey, 0.0f, colGas, 0u});
    lines.push_back({ex - dirX * 5.5f - perpX * 3.5f, ey - dirY * 5.5f - perpY * 3.5f, 0.0f, colGas, 0u});

    m_plateLinesVertCount = static_cast<uint32_t>(lines.size());
    glBindBuffer(GL_ARRAY_BUFFER, m_plateLinesVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(lines.size() * sizeof(sim::SimLineVertex)),
                 lines.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void SimViewport3D::uploadActiveLayerBuffers() {
    if (!m_glReady) return;
    m_activeLayerUploadPending = false;

    if (!m_activeLayer) {
        m_activeMarkTotalVerts = 0;
        m_activeJumpTotalVerts = 0;
        return;
    }

    const auto& mv = m_activeLayer->markVertices;
    m_activeMarkTotalVerts = static_cast<uint32_t>(mv.size());
    glBindBuffer(GL_ARRAY_BUFFER, m_activeMarkVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(mv.size() * sizeof(sim::SimLineVertex)),
                 mv.empty() ? nullptr : mv.data(),
                 GL_STATIC_DRAW);

    const auto& jv = m_activeLayer->jumpVertices;
    m_activeJumpTotalVerts = static_cast<uint32_t>(jv.size());
    glBindBuffer(GL_ARRAY_BUFFER, m_activeJumpVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(jv.size() * sizeof(sim::SimLineVertex)),
                 jv.empty() ? nullptr : jv.data(),
                 GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void SimViewport3D::appendWireVerticesToChunks(const std::vector<sim::SimLineVertex>& verts) {
    if (verts.empty() || !m_glReady) return;
    std::size_t idx = 0;
    while (idx < verts.size()) {
        if (m_tier1GpuBytes >= MAX_TIER1_VRAM_BYTES) break;

        if (m_tier1WireChunks.empty() ||
            m_tier1WireChunks.back().count + 2u > m_tier1WireChunks.back().capacity) {
            GpuLineChunk chunk{};
            chunk.capacity = kWireChunkCapacity;
            glGenVertexArrays(1, &chunk.vao);
            glGenBuffers(1, &chunk.vbo);
            glBindVertexArray(chunk.vao);
            glBindBuffer(GL_ARRAY_BUFFER, chunk.vbo);
            glBufferData(GL_ARRAY_BUFFER,
                         static_cast<GLsizeiptr>(chunk.capacity * sizeof(sim::SimLineVertex)),
                         nullptr, GL_DYNAMIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(sim::SimLineVertex),
                                  reinterpret_cast<const void*>(offsetof(sim::SimLineVertex, x)));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(sim::SimLineVertex),
                                  reinterpret_cast<const void*>(offsetof(sim::SimLineVertex, rgba)));
            glEnableVertexAttribArray(2);
            glVertexAttribIPointer(2, 1, GL_UNSIGNED_INT, sizeof(sim::SimLineVertex),
                                   reinterpret_cast<const void*>(offsetof(sim::SimLineVertex, flagsBits)));
            glBindVertexArray(0);
            m_tier1WireChunks.push_back(chunk);
            m_tier1GpuBytes += static_cast<std::size_t>(chunk.capacity) * sizeof(sim::SimLineVertex);
        }

        GpuLineChunk& dst = m_tier1WireChunks.back();
        const std::size_t room = dst.capacity - dst.count;
        std::size_t take = (std::min)(room, verts.size() - idx);
        take &= ~static_cast<std::size_t>(1u); // preserve GL_LINES pairs
        if (take == 0) break;

        glBindBuffer(GL_ARRAY_BUFFER, dst.vbo);
        glBufferSubData(GL_ARRAY_BUFFER,
                        static_cast<GLintptr>(dst.count * sizeof(sim::SimLineVertex)),
                        static_cast<GLsizeiptr>(take * sizeof(sim::SimLineVertex)),
                        &verts[idx]);
        dst.count += static_cast<uint32_t>(take);
        idx += take;
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void SimViewport3D::appendQuadVerticesToChunks(const std::vector<sim::SimStrataVertex>& verts) {
    if (verts.empty() || !m_glReady) return;
    std::size_t idx = 0;
    while (idx < verts.size()) {
        if (m_tier1GpuBytes >= MAX_TIER1_VRAM_BYTES) break;

        if (m_tier1QuadChunks.empty() ||
            m_tier1QuadChunks.back().count + 3u > m_tier1QuadChunks.back().capacity) {
            GpuStrataChunk chunk{};
            chunk.capacity = kStrataChunkCapacity;
            glGenVertexArrays(1, &chunk.vao);
            glGenBuffers(1, &chunk.vbo);
            glBindVertexArray(chunk.vao);
            glBindBuffer(GL_ARRAY_BUFFER, chunk.vbo);
            glBufferData(GL_ARRAY_BUFFER,
                         static_cast<GLsizeiptr>(chunk.capacity * sizeof(sim::SimStrataVertex)),
                         nullptr, GL_DYNAMIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(sim::SimStrataVertex),
                                  reinterpret_cast<const void*>(offsetof(sim::SimStrataVertex, x)));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(sim::SimStrataVertex),
                                  reinterpret_cast<const void*>(offsetof(sim::SimStrataVertex, nx)));
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(sim::SimStrataVertex),
                                  reinterpret_cast<const void*>(offsetof(sim::SimStrataVertex, rgba)));
            glEnableVertexAttribArray(3);
            glVertexAttribIPointer(3, 1, GL_UNSIGNED_INT, sizeof(sim::SimStrataVertex),
                                   reinterpret_cast<const void*>(offsetof(sim::SimStrataVertex, flagsBits)));
            glBindVertexArray(0);
            m_tier1QuadChunks.push_back(chunk);
            m_tier1GpuBytes += static_cast<std::size_t>(chunk.capacity) * sizeof(sim::SimStrataVertex);
        }

        GpuStrataChunk& dst = m_tier1QuadChunks.back();
        const std::size_t room = dst.capacity - dst.count;
        std::size_t take = (std::min)(room, verts.size() - idx);
        take -= (take % 3u); // preserve GL_TRIANGLES triples
        if (take == 0) break;

        glBindBuffer(GL_ARRAY_BUFFER, dst.vbo);
        glBufferSubData(GL_ARRAY_BUFFER,
                        static_cast<GLintptr>(dst.count * sizeof(sim::SimStrataVertex)),
                        static_cast<GLsizeiptr>(take * sizeof(sim::SimStrataVertex)),
                        &verts[idx]);
        dst.count += static_cast<uint32_t>(take);
        idx += take;
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void SimViewport3D::flushPendingTier1ToGpu() {
    if (!m_glReady) return;

    if (m_tier1ClearPending) {
        m_tier1ClearPending = false;
        for (auto& c : m_tier1WireChunks) c.count = 0;
        for (auto& c : m_tier1QuadChunks) c.count = 0;
        // Release surplus chunks if more than 2 were allocated so memory shrinks immediately on Reset
        while (m_tier1WireChunks.size() > 1u) {
            auto c = m_tier1WireChunks.back();
            m_tier1WireChunks.pop_back();
            if (c.vbo) glDeleteBuffers(1, &c.vbo);
            if (c.vao) glDeleteVertexArrays(1, &c.vao);
        }
        while (m_tier1QuadChunks.size() > 1u) {
            auto c = m_tier1QuadChunks.back();
            m_tier1QuadChunks.pop_back();
            if (c.vbo) glDeleteBuffers(1, &c.vbo);
            if (c.vao) glDeleteVertexArrays(1, &c.vao);
        }
        m_tier1GpuBytes =
            m_tier1WireChunks.size() * kWireChunkCapacity * sizeof(sim::SimLineVertex) +
            m_tier1QuadChunks.size() * kStrataChunkCapacity * sizeof(sim::SimStrataVertex);
    }

    if (!m_pendingTier1Strata.empty()) {
        for (const sim::Tier1LayerStrata& s : m_pendingTier1Strata) {
            appendWireVerticesToChunks(s.wireVertices);
            appendQuadVerticesToChunks(s.quadVertices);
        }
        m_pendingTier1Strata.clear();
    }
}

QVector3D SimViewport3D::cameraEyePosition() const {
    const float yaw = m_camYawDeg * kDegToRad;
    const float pitch = m_camPitchDeg * kDegToRad;
    const float cosP = std::cos(pitch);
    const QVector3D offset(
        m_camDistance * cosP * std::cos(yaw),
        m_camDistance * cosP * std::sin(yaw),
        m_camDistance * std::sin(pitch));
    return m_camTarget + offset;
}

QMatrix4x4 SimViewport3D::computeViewMatrix() const {
    QMatrix4x4 view;
    const QVector3D eye = cameraEyePosition();
    // Handle near-vertical top/bottom pitch cleanly without gimbal flip
    QVector3D up(0.0f, 0.0f, 1.0f);
    if (std::abs(m_camPitchDeg) > 87.5f) {
        const float yaw = m_camYawDeg * kDegToRad;
        const float sign = (m_camPitchDeg >= 0.0f) ? -1.0f : 1.0f;
        up = QVector3D(sign * std::cos(yaw), sign * std::sin(yaw), 0.0f);
    }
    view.lookAt(eye, m_camTarget, up);
    return view;
}

QMatrix4x4 SimViewport3D::computeProjMatrix(float aspect) const {
    QMatrix4x4 proj;
    const float safeAspect = (std::max)(0.1f, aspect);
    if (m_topOrthoMode) {
        const float halfH = (std::max)(2.0f, 0.42f * m_camDistance);
        const float halfW = halfH * safeAspect;
        proj.ortho(-halfW, halfW, -halfH, halfH, -2000.0f, 4000.0f);
    } else {
        const float nearPlane = (std::max)(0.25f, m_camDistance * 0.008f);
        const float farPlane = (std::max)(2500.0f, m_camDistance * 10.0f);
        proj.perspective(38.0f, safeAspect, nearPlane, farPlane);
    }
    return proj;
}

void SimViewport3D::drawOrientationTriad() {
    if (!m_glReady || m_triadVertCount == 0) return;

    const qreal dpr = devicePixelRatioF();
    const int vpSize = static_cast<int>(76.0 * dpr);
    const int margin = static_cast<int>(10.0 * dpr);
    glViewport(margin, margin, vpSize, vpSize);
    glClear(GL_DEPTH_BUFFER_BIT);

    QMatrix4x4 view = computeViewMatrix();
    view.setColumn(3, QVector4D(0.0f, 0.0f, -3.4f, 1.0f)); // strip translation, place in front of lens
    QMatrix4x4 proj;
    proj.ortho(-1.55f, 1.55f, -1.55f, 1.55f, 0.1f, 10.0f);
    const QMatrix4x4 mvp = proj * view;

    m_lineShader->bind();
    m_lineShader->setUniformValue("uMvp", mvp);
    glUniform1ui(glGetUniformLocation(m_lineShader->programId(), "uVisibleMask"), 0xFFFFFFFFu);
    glUniform1ui(glGetUniformLocation(m_lineShader->programId(), "uHideSupports"), 0u);
    m_lineShader->setUniformValue("uAlphaScale", 1.0f);
    m_lineShader->setUniformValue("uUseOverride", 0.0f);

    glBindVertexArray(m_triadVao);
    glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(m_triadVertCount));
    glBindVertexArray(0);
    m_lineShader->release();
}

void SimViewport3D::paintGL() {
    if (!m_glReady) {
        QPainter p(this);
        p.fillRect(rect(), QColor("#141923"));
        p.setPen(QColor("#94A3B8"));
        p.drawText(rect(), Qt::AlignCenter,
                   "OpenGL 3.3 Core context unavailable on this display adapter.\n"
                   "Simulation engine and telemetry remain fully operational.");
        return;
    }

    if (m_plateDirty) rebuildBuildPlateBuffer();
    if (m_activeLayerUploadPending) uploadActiveLayerBuffers();
    flushPendingTier1ToGpu();

    const qreal dpr = devicePixelRatioF();
    const int fbW = (std::max)(1, static_cast<int>(width() * dpr));
    const int fbH = (std::max)(1, static_cast<int>(height() * dpr));
    glViewport(0, 0, fbW, fbH);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // 1. Dark-slate background gradient
    glDisable(GL_DEPTH_TEST);
    m_bgShader->bind();
    glBindVertexArray(m_emptyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    m_bgShader->release();

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);

    const QMatrix4x4 view = computeViewMatrix();
    const QMatrix4x4 proj = computeProjMatrix(static_cast<float>(fbW) / static_cast<float>(fbH));
    const QMatrix4x4 mvp = proj * view;
    const QVector3D eye = cameraEyePosition();

    const uint32_t effectiveMask = m_thermalMask | (1u << sim::SIM_JUMP_SEGMENT_BIT);
    const uint32_t hideSupp = m_showSupports ? 0u : 1u;

    // 2. Build Plate + mm Grid + Gas-Flow Arrow
    m_lineShader->bind();
    m_lineShader->setUniformValue("uMvp", mvp);
    const GLint locMask = glGetUniformLocation(m_lineShader->programId(), "uVisibleMask");
    const GLint locHideSupp = glGetUniformLocation(m_lineShader->programId(), "uHideSupports");
    glUniform1ui(locMask, 0xFFFFFFFFu);
    glUniform1ui(locHideSupp, 0u);
    m_lineShader->setUniformValue("uAlphaScale", 1.0f);
    m_lineShader->setUniformValue("uUseOverride", 0.0f);
    m_lineShader->setUniformValue("uOverrideColor", QVector4D(1.0f, 1.0f, 1.0f, 1.0f));

    if (m_plateFillVertCount > 0) {
        glDepthMask(GL_FALSE);
        glBindVertexArray(m_plateFillVao);
        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(m_plateFillVertCount));
        glDepthMask(GL_TRUE);
    }
    if (m_plateLinesVertCount > 0) {
        glBindVertexArray(m_plateLinesVao);
        glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(m_plateLinesVertCount));
    }
    glBindVertexArray(0);
    m_lineShader->release();

    // 3. Tier 1: Growing 3D Part Body (Layers 0 .. k-1)
    if (m_showGrowing3DPart) {
        if (m_growthMode == GrowthRenderMode::ShadedStrata) {
            m_strataShader->bind();
            m_strataShader->setUniformValue("uMvp", mvp);
            m_strataShader->setUniformValue("uCamEye", eye);
            glUniform1ui(glGetUniformLocation(m_strataShader->programId(), "uVisibleMask"), m_thermalMask);
            glUniform1ui(glGetUniformLocation(m_strataShader->programId(), "uHideSupports"), hideSupp);
            for (const GpuStrataChunk& c : m_tier1QuadChunks) {
                if (c.count == 0) continue;
                glBindVertexArray(c.vao);
                glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(c.count));
            }
            glBindVertexArray(0);
            m_strataShader->release();
        } else {
            m_lineShader->bind();
            m_lineShader->setUniformValue("uMvp", mvp);
            glUniform1ui(locMask, m_thermalMask);
            glUniform1ui(locHideSupp, hideSupp);
            m_lineShader->setUniformValue("uAlphaScale", 0.72f);
            m_lineShader->setUniformValue("uUseOverride", 0.0f);
            for (const GpuLineChunk& c : m_tier1WireChunks) {
                if (c.count == 0) continue;
                glBindVertexArray(c.vao);
                glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(c.count));
            }
            glBindVertexArray(0);
            m_lineShader->release();
        }
    }

    // 4. Tier 2: Active Melting Layer (Layer k)
    m_lineShader->bind();
    m_lineShader->setUniformValue("uMvp", mvp);
    glUniform1ui(locMask, effectiveMask);
    glUniform1ui(locHideSupp, hideSupp);

    if (m_activeMarkTotalVerts > 0) {
        const uint32_t revealed = (std::min)(m_frameState.revealedMarkVertices, m_activeMarkTotalVerts);
        glBindVertexArray(m_activeMarkVao);

        // Unmelted remaining vectors on active layer (subtle ghost preview)
        if (m_showUnmeltedGhost && revealed < m_activeMarkTotalVerts) {
            m_lineShader->setUniformValue("uUseOverride", 1.0f);
            m_lineShader->setUniformValue("uOverrideColor", QVector4D(0.38f, 0.45f, 0.56f, 0.16f));
            m_lineShader->setUniformValue("uAlphaScale", 1.0f);
            glDrawArrays(GL_LINES,
                         static_cast<GLint>(revealed),
                         static_cast<GLsizei>(m_activeMarkTotalVerts - revealed));
        }

        // Solidified / melted thermal vectors revealed behind laser dot
        if (revealed > 0) {
            m_lineShader->setUniformValue("uUseOverride", 0.0f);
            m_lineShader->setUniformValue("uAlphaScale", 1.0f);
            glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(revealed));
        }
    }

    // Optional non-lasing jump paths
    if (m_showJumpPaths && m_activeJumpTotalVerts > 0) {
        const uint32_t jRev = (std::min)(m_frameState.revealedJumpVertices, m_activeJumpTotalVerts);
        if (jRev > 0) {
            m_lineShader->setUniformValue("uUseOverride", 0.0f);
            m_lineShader->setUniformValue("uAlphaScale", 0.65f);
            glBindVertexArray(m_activeJumpVao);
            glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(jRev));
        }
    }

    // Dynamic scratch segments: active partial vector + glowing hot trail + recoater blade sweep
    std::vector<sim::SimLineVertex> dynVerts;
    dynVerts.reserve(32);
    if (m_frameState.hasPartialMark) {
        dynVerts.push_back(m_frameState.partialMarkA);
        dynVerts.push_back(m_frameState.partialMarkB);
    }
    if (m_showJumpPaths && m_frameState.hasPartialJump) {
        dynVerts.push_back(m_frameState.partialJumpA);
        dynVerts.push_back(m_frameState.partialJumpB);
    }
    for (const auto& hv : m_frameState.hotTrailVertices) {
        dynVerts.push_back(hv);
    }
    if (m_frameState.recoaterActive) {
        const float hx = 0.5f * m_bedWidthMm;
        const float hy = 0.5f * m_bedDepthMm;
        const float sweepX = -hx + m_frameState.recoaterProgress * (2.0f * hx);
        const uint32_t recCol = marc::packRgba(251, 191, 36, 225);
        dynVerts.push_back({sweepX, -hy, m_frameState.zHeightMm + 0.05f, recCol, 0u});
        dynVerts.push_back({sweepX,  hy, m_frameState.zHeightMm + 0.05f, recCol, 0u});
    }

    if (!dynVerts.empty()) {
        glBindBuffer(GL_ARRAY_BUFFER, m_dynamicLinesVbo);
        if (dynVerts.size() > m_dynamicLinesCap) {
            m_dynamicLinesCap = static_cast<uint32_t>(dynVerts.size() * 2u);
            glBufferData(GL_ARRAY_BUFFER,
                         static_cast<GLsizeiptr>(m_dynamicLinesCap * sizeof(sim::SimLineVertex)),
                         nullptr, GL_DYNAMIC_DRAW);
        }
        glBufferSubData(GL_ARRAY_BUFFER, 0,
                        static_cast<GLsizeiptr>(dynVerts.size() * sizeof(sim::SimLineVertex)),
                        dynVerts.data());
        glBindBuffer(GL_ARRAY_BUFFER, 0);

        m_lineShader->setUniformValue("uUseOverride", 0.0f);
        m_lineShader->setUniformValue("uAlphaScale", 1.0f);
        glBindVertexArray(m_dynamicLinesVao);
        glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(dynVerts.size()));
    }

    glBindVertexArray(0);
    m_lineShader->release();

    // 5. Crisp Constant-Screen-Size Red Laser Dot / Jump Reticle
    if (m_showLaserDot && m_frameState.hasLaserSpot && (m_frameState.isLasing || m_showJumpPaths)) {
        m_spotShader->bind();
        m_spotShader->setUniformValue("uMvp", mvp);
        m_spotShader->setUniformValue(
            "uSpotWorld", QVector3D(m_frameState.laserX, m_frameState.laserY, m_frameState.laserZ));
        m_spotShader->setUniformValue(
            "uViewportPx", QVector2D(static_cast<float>(fbW), static_cast<float>(fbH)));
        m_spotShader->setUniformValue("uRadiusPx", static_cast<float>(13.0 * dpr));
        m_spotShader->setUniformValue("uIsLasing", m_frameState.isLasing ? 1 : 0);
        m_spotShader->setUniformValue("uIsPoint", m_frameState.isPointExposure ? 1 : 0);

        glDepthMask(GL_FALSE);
        glBindVertexArray(m_emptyVao);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glBindVertexArray(0);
        glDepthMask(GL_TRUE);
        m_spotShader->release();
    }

    // 6. Corner XYZ Orientation Triad
    drawOrientationTriad();
}

// ============================================================================
// Public Scene & Visualization API
// ============================================================================

void SimViewport3D::setBuildPlateConfig(float bedWidthMm, float bedDepthMm, float gasFlowAngleDeg) {
    m_bedWidthMm = (bedWidthMm > 10.0f) ? bedWidthMm : 200.0f;
    m_bedDepthMm = (bedDepthMm > 10.0f) ? bedDepthMm : 200.0f;
    m_gasFlowAngleDeg = gasFlowAngleDeg;
    m_plateDirty = true;
    fitToBuildPlate();
    update();
}

void SimViewport3D::clearTier1Geometry() {
    m_pendingTier1Strata.clear();
    m_tier1ClearPending = true;
    update();
}

void SimViewport3D::appendTier1StrataBatch(const std::vector<sim::Tier1LayerStrata>& batch) {
    if (batch.empty()) return;
    for (const auto& s : batch) {
        m_pendingTier1Strata.push_back(s);
    }
    update();
}

void SimViewport3D::setActiveLayer(std::shared_ptr<const sim::CompiledLayerPlayback> layer) {
    m_activeLayer = std::move(layer);
    m_activeLayerUploadPending = true;
    m_frameState = sim::SimFrameRenderState{};
    if (m_activeLayer) {
        m_frameState.layerIndex = m_activeLayer->layerIndex;
        m_frameState.zHeightMm = m_activeLayer->zHeightMm;
    }
    update();
}

void SimViewport3D::updateFrameState(const sim::SimFrameRenderState& state) {
    m_frameState = state;
    update();
}

void SimViewport3D::clearAllScene() {
    m_activeLayer.reset();
    m_activeLayerUploadPending = true;
    m_frameState = sim::SimFrameRenderState{};
    clearTier1Geometry();
}

void SimViewport3D::setShowLaserDot(bool show) { m_showLaserDot = show; update(); }
void SimViewport3D::setShowJumpPaths(bool show) { m_showJumpPaths = show; update(); }
void SimViewport3D::setShowSupports(bool show) { m_showSupports = show; update(); }
void SimViewport3D::setShowGrowing3DPart(bool show) { m_showGrowing3DPart = show; update(); }
void SimViewport3D::setShowUnmeltedGhost(bool show) { m_showUnmeltedGhost = show; update(); }
void SimViewport3D::setGrowthRenderMode(GrowthRenderMode mode) { m_growthMode = mode; update(); }
void SimViewport3D::setThermalVisibilityMask(uint32_t mask) { m_thermalMask = mask; update(); }

// ============================================================================
// CAD Camera Presets & Mouse Interaction
// ============================================================================

void SimViewport3D::setViewIsometric() {
    m_topOrthoMode = false;
    m_camYawDeg = -45.0f;
    m_camPitchDeg = 35.264f;
    update();
}

void SimViewport3D::setViewTop() {
    m_topOrthoMode = true;
    m_camYawDeg = -90.0f;
    m_camPitchDeg = 89.9f;
    update();
}

void SimViewport3D::setViewFront() {
    m_topOrthoMode = false;
    m_camYawDeg = -90.0f;
    m_camPitchDeg = 4.0f;
    update();
}

void SimViewport3D::setViewSide() {
    m_topOrthoMode = false;
    m_camYawDeg = 0.0f;
    m_camPitchDeg = 4.0f;
    update();
}

void SimViewport3D::fitToBuildPlate() {
    const float span = (std::max)(m_bedWidthMm, m_bedDepthMm);
    const float activeZ = m_activeLayer ? m_activeLayer->zHeightMm : 0.0f;
    m_camTarget = QVector3D(0.0f, 0.0f, 0.4f * activeZ);
    m_camDistance = (std::max)(60.0f, span * 1.48f);
    update();
}

void SimViewport3D::resetCamera() {
    m_topOrthoMode = false;
    m_camYawDeg = -42.0f;
    m_camPitchDeg = 34.0f;
    fitToBuildPlate();
}

void SimViewport3D::mousePressEvent(QMouseEvent* event) {
    m_dragButton = event->button();
    m_lastMousePos = event->pos();
    m_panActive = (event->button() == Qt::MiddleButton) ||
                  ((event->modifiers() & Qt::ShiftModifier) != 0);
    event->accept();
}

void SimViewport3D::mouseMoveEvent(QMouseEvent* event) {
    if (m_dragButton == Qt::NoButton) return;

    const QPoint delta = event->pos() - m_lastMousePos;
    m_lastMousePos = event->pos();

    if (m_panActive || (m_topOrthoMode && m_dragButton == Qt::RightButton)) {
        const QMatrix4x4 view = computeViewMatrix();
        const QVector3D right(view(0, 0), view(0, 1), view(0, 2));
        const QVector3D up(view(1, 0), view(1, 1), view(1, 2));
        const float scale = m_camDistance * 0.00125f;
        m_camTarget -= right * (static_cast<float>(delta.x()) * scale);
        m_camTarget += up * (static_cast<float>(delta.y()) * scale);
        update();
    } else if (m_dragButton == Qt::LeftButton || m_dragButton == Qt::RightButton) {
        if (m_topOrthoMode) {
            // Exiting locked 2D top ortho smoothly into 3D orbit when orbiting
            m_topOrthoMode = false;
        }
        m_camYawDeg -= static_cast<float>(delta.x()) * 0.35f;
        m_camPitchDeg = (std::max)(-88.0f, (std::min)(89.5f,
            m_camPitchDeg + static_cast<float>(delta.y()) * 0.32f));
        update();
    }
    event->accept();
}

void SimViewport3D::mouseReleaseEvent(QMouseEvent* event) {
    m_dragButton = Qt::NoButton;
    m_panActive = false;
    event->accept();
}

void SimViewport3D::mouseDoubleClickEvent(QMouseEvent* event) {
    fitToBuildPlate();
    event->accept();
}

void SimViewport3D::wheelEvent(QWheelEvent* event) {
    const int angle = event->angleDelta().y();
    if (angle == 0) return;

    const float factor = std::pow(0.86f, static_cast<float>(angle) / 120.0f);
    const float prevDist = m_camDistance;
    m_camDistance = (std::max)(4.0f, (std::min)(2500.0f, m_camDistance * factor));

    // Subtle cursor-centered zoom shift in camera screen plane
    if (width() > 10 && height() > 10) {
        const QPointF pos = event->position();
        const float nx = (2.0f * static_cast<float>(pos.x()) / static_cast<float>(width())) - 1.0f;
        const float ny = 1.0f - (2.0f * static_cast<float>(pos.y()) / static_cast<float>(height()));
        const QMatrix4x4 view = computeViewMatrix();
        const QVector3D right(view(0, 0), view(0, 1), view(0, 2));
        const QVector3D up(view(1, 0), view(1, 1), view(1, 2));
        const float shift = (prevDist - m_camDistance) * 0.28f;
        m_camTarget += (right * nx + up * ny) * shift;
    }

    update();
    event->accept();
}
