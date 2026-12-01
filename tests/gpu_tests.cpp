// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/gpurenderer.h"
#include "render/gputexture.h"
#include "render/bloomutils.h"

#include <core/backendoutput.h>
#include <core/output.h>
#include <core/rendertarget.h>
#include <core/renderviewport.h>
#include <opengl/eglcontext.h>
#include <opengl/egldisplay.h>
#include <opengl/glplatform.h>
#include <opengl/glshadermanager.h>

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>

#include <cmath>

using namespace KWin;

class GpuTests final : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void initTestCase();
    void cleanupTestCase();
    void storageRetainsHdrValues();
    void srgbUploadDecodesAndPreservesState();
    void darkBackgroundRoundTrips_data();
    void darkBackgroundRoundTrips();
    void backgroundAllocationFailureCanRetry();
    void bloomAllocationFailureCanRetry();
    void outputAllocationIsTrackedPerFrame();
    void particleClearTracksPreviousFootprint();
    void outputTargetsReleaseIndependently();
    void gpuResourcesFollowEglContext();
    void failedGpuContextIsReleasedOnReplacement();
    void brightSourceProducesBloom_data();
    void brightSourceProducesBloom();
    void movingBloomMatchesFullRepaint_data();
    void movingBloomMatchesFullRepaint();
    void trailBloomBoundsMatchFullSource_data();
    void trailBloomBoundsMatchFullSource();
    void overlayOnlyWritesDesktopDamage_data();
    void overlayOnlyWritesDesktopDamage();
    void compositingWithAndWithoutDesktop_data();
    void compositingWithAndWithoutDesktop();
    void hdrToSdrClearsPreviousGlow();
    void wideGamutDesktopPreserved_data();
    void wideGamutDesktopPreserved();
    void incrementalDesktopBloomMatchesFullRepaint_data();
    void incrementalDesktopBloomMatchesFullRepaint();
    void transparentParticleLayerBlendsAndReuses_data();
    void transparentParticleLayerBlendsAndReuses();
    void linearBlendingUsesGameSdr_data();
    void linearBlendingUsesGameSdr();
    void outputColorMatchesGameWorkingSpace_data();
    void outputColorMatchesGameWorkingSpace();
    void patternedBackgroundRoundTrips_data();
    void patternedBackgroundRoundTrips();
    void particleMaterialsMatchUnityBlending_data();
    void particleMaterialsMatchUnityBlending();
    void overlappingParticlesUseAdditiveBlendEquation();

private:
    QTemporaryDir m_data;
    std::unique_ptr<EglDisplay> m_display;
    std::shared_ptr<EglContext> m_context;
};

void GpuTests::initTestCase()
{
    if (!epoxy_has_egl_extension(EGL_NO_DISPLAY, "EGL_MESA_platform_surfaceless")) {
        QSKIP("需要 Mesa surfaceless EGL；无需启动或修改桌面会话");
    }
    m_display = EglDisplay::create(
        eglGetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr), nullptr);
    if (!m_display) {
        QSKIP("无法创建离屏 EGL display");
    }
    m_context = EglContext::create(m_display.get(), EGL_NO_CONFIG_KHR, nullptr);
    if (!m_context) {
        QSKIP("无法创建 KWin 离屏 GLES 上下文");
    }
    qInfo() << "GPU regression context:" << reinterpret_cast<const char *>(glGetString(GL_VERSION));

    // Stage the textures in a temporary user directory.
    QVERIFY(m_data.isValid());
    qputenv("XDG_DATA_HOME", m_data.path().toUtf8());
    const QString dataRoot = m_data.path() + QStringLiteral("/kwin/effects/ba-click-fx/");
    const QString assets = dataRoot + QStringLiteral("assets/");
    QVERIFY(QDir().mkpath(assets));
    const QDir source(QStringLiteral(BA_CLICK_FX_SOURCE_DIR "/assets"));
    for (const QString &file : source.entryList(QDir::Files)) {
        QVERIFY(QFile::copy(source.filePath(file), assets + file));
    }

    // Simulate an older user installation whose composite shader always writes opaque pixels.
    QVERIFY(QDir().mkpath(dataRoot + QStringLiteral("shader")));
    QFile staleComposite(dataRoot + QStringLiteral("shader/composite.frag"));
    QVERIFY(staleComposite.open(QIODevice::WriteOnly | QIODevice::Truncate));
    const QByteArray staleSource = QByteArrayLiteral(R"(#version 140
        uniform sampler2D u_hdrTexture;
        in vec2 v_texcoord;
        out vec4 out_color;
        void main() { out_color = vec4(texture(u_hdrTexture, v_texcoord).rgb, 1.0); }
    )");
    QCOMPARE(staleComposite.write(staleSource), staleSource.size());
}

void GpuTests::cleanupTestCase()
{
    m_context.reset();
    m_display.reset();
}

static std::array<float, 4> readPixel(int x, int y)
{
    std::array<float, 4> pixel{};
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_FLOAT, pixel.data());
    return pixel;
}

void GpuTests::particleMaterialsMatchUnityBlending_data()
{
    QTest::addColumn<QString>("material");
    QTest::addColumn<float>("threshold");
    QTest::newRow("Ring") << QStringLiteral("alphablend_add") << 0.f;
    QTest::newRow("Triangle") << QStringLiteral("additive") << 0.f;
    QTest::newRow("Dissolve-visible") << QStringLiteral("dissolve") << .2f;
    QTest::newRow("Dissolve-discarded") << QStringLiteral("dissolve") << .3f;
}

void GpuTests::particleMaterialsMatchUnityBlending()
{
    QFETCH(QString, material);
    QFETCH(float, threshold);
    auto output = baclickfx::allocateTexture(GL_RGBA16F, QSize(8, 8));
    GLFramebuffer fbo(output.get());
    QVERIFY(fbo.valid());
    QImage image(2, 2, QImage::Format_RGBA8888);
    image.fill(QColor(128, 64, 192, 128));
    auto texture = baclickfx::uploadSrgbTexture(image);
    texture->setFilter(GL_LINEAR);
    QFile fragment(QStringLiteral(BA_CLICK_FX_SOURCE_DIR "/shader/") + material + QStringLiteral(".frag"));
    QVERIFY(fragment.open(QIODevice::ReadOnly));
    const QByteArray fragmentSource = fragment.readAll().replace("#version 140", "");
    auto shader = ShaderManager::instance()->loadShaderFromCode(R"(
        out vec2 v_texcoord;
        out vec4 v_color;
        out float v_custom0;
        uniform float threshold;
        void main() {
            vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
            gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
            v_texcoord = vec2(.5); v_color = vec4(2, 3, 4, .5); v_custom0 = threshold;
        }
    )", fragmentSource);
    QVERIFY(shader);
    GLFramebuffer::pushFramebuffer(&fbo);
    const GLfloat background[]{.25f, .125f, .0625f, 1};
    glClearBufferfv(GL_COLOR, 0, background);
    glEnable(GL_BLEND);
    const bool ring = material == QStringLiteral("alphablend_add");
    const bool dissolve = material == QStringLiteral("dissolve");
    glBlendFuncSeparate(ring ? GL_ONE : dissolve ? GL_SRC_ALPHA : GL_ONE,
        ring ? GL_ONE_MINUS_SRC_ALPHA : GL_ONE, GL_ONE, ring ? GL_ONE_MINUS_SRC_ALPHA : GL_ONE);
    ShaderManager::instance()->pushShader(shader.get());
    shader->setUniform("u_texture", 0);
    shader->setUniform("threshold", threshold);
    glActiveTexture(GL_TEXTURE0);
    texture->bind();
    GLuint vao = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    const auto pixel = readPixel(4, 4);
    glBindVertexArray(0);
    glDeleteVertexArrays(1, &vao);
    ShaderManager::instance()->popShader();
    glDisable(GL_BLEND);
    GLFramebuffer::popFramebuffer();
    const double tex[]{baclickfx::srgbToLinearChannel(128.0 / 255),
        baclickfx::srgbToLinearChannel(64.0 / 255), baclickfx::srgbToLinearChannel(192.0 / 255)};
    const double alpha = 128.0 / 255;
    for (int ch = 0; ch < 3; ++ch) {
        double expected = background[ch];
        if (ring) {
            expected = tex[ch] * (ch + 2) * tex[0] + expected * (1 - tex[0] * .5);
        } else if (!dissolve || alpha * .5 >= threshold) {
            expected += tex[ch] * (ch + 2) * .5 * alpha;
        }
        QVERIFY2(std::abs(pixel[ch] - expected) < .002,
            qPrintable(QStringLiteral("%1 channel=%2 actual=%3 expected=%4")
                .arg(material).arg(ch).arg(pixel[ch]).arg(expected)));
    }
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::storageRetainsHdrValues()
{
    auto texture = baclickfx::allocateTexture(GL_RGBA16F, QSize(8, 8));
    QVERIFY(texture);
    GLFramebuffer fbo(texture.get());
    QVERIFY(fbo.valid());
    GLFramebuffer::pushFramebuffer(&fbo);
    GLint componentType = 0;
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                          GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &componentType);
    const GLfloat color[] = {4.0f, 2.0f, 0.0001f, 1.0f};
    glClearBufferfv(GL_COLOR, 0, color);
    const auto pixel = readPixel(0, 0);
    GLFramebuffer::popFramebuffer();
    QCOMPARE(componentType, GLint(GL_FLOAT));
    QCOMPARE(pixel[0], 4.0f);
    QCOMPARE(pixel[1], 2.0f);
    QVERIFY(std::abs(pixel[2] - color[2]) < 1e-7f);
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::srgbUploadDecodesAndPreservesState()
{
    auto output = baclickfx::allocateTexture(GL_RGBA16F, QSize(8, 8));
    output->bind();
    glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 16);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 2);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 3);
    QImage image(3, 2, QImage::Format_RGBA8888);
    image.fill(QColor(255, 255, 255, 128));
    auto texture = baclickfx::uploadSrgbTexture(image);
    QVERIFY(texture);
    GLint binding = 0, alignment = 0, rowLength = 0, skipPixels = 0, skipRows = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &binding);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
    glGetIntegerv(GL_UNPACK_ROW_LENGTH, &rowLength);
    glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &skipPixels);
    glGetIntegerv(GL_UNPACK_SKIP_ROWS, &skipRows);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    QCOMPARE(GLuint(binding), output->texture());
    QCOMPARE(alignment, 8);
    QCOMPARE(rowLength, 16);
    QCOMPARE(skipPixels, 2);
    QCOMPARE(skipRows, 3);

    GLFramebuffer fbo(output.get());
    QVERIFY(fbo.valid());
    GLFramebuffer::pushFramebuffer(&fbo);
    auto shader = ShaderManager::instance()->loadShaderFromCode(R"(
        void main() {
            vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
            gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
        }
    )", R"(
        uniform sampler2D source;
        out vec4 fragColor;
        void main() { fragColor = texture(source, vec2(0.5)); }
    )");
    QVERIFY(shader);
    ShaderManager::instance()->pushShader(shader.get());
    shader->setUniform("source", 0);
    glActiveTexture(GL_TEXTURE0);
    texture->bind();
    GLuint vao = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    const auto pixel = readPixel(4, 4);
    glBindVertexArray(0);
    glDeleteVertexArrays(1, &vao);
    ShaderManager::instance()->popShader();
    GLFramebuffer::popFramebuffer();
    // Unity RGB 不受独立 Alpha 通道影响；着色器负责应用透明度。
    const float expected = 1.0f;
    QVERIFY(std::abs(pixel[0] - expected) < 0.001f);
    QVERIFY(std::abs(pixel[3] - 128.0f / 255.0f) < 0.001f);
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::darkBackgroundRoundTrips_data()
{
    QTest::addColumn<bool>("direct");
    QTest::addColumn<double>("scale");
    QTest::newRow("direct") << true << 1.0;
    QTest::newRow("direct-fractional") << true << 1.6;
    QTest::newRow("blit") << false << 1.0;
    QTest::newRow("blit-fractional") << false << 1.6;
}

void GpuTests::darkBackgroundRoundTrips()
{
    QFETCH(bool, direct);
    QFETCH(double, scale);
    const QSize size(128, 96);
    auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
    QVERIFY(texture);
    GLFramebuffer fbo(texture.get());
    QVERIFY(fbo.valid());
    GLFramebuffer wrapper(fbo.handle(), size); // 无可采样附件，覆盖 blit 回退路径。
    const auto cd = std::make_shared<ColorDescription>(Colorimetry::BT709,
        TransferFunction(TransferFunction::gamma22, 0, 80), 80, 0, 80, 80);
    RenderTarget target(direct ? &fbo : &wrapper, cd);
    RenderViewport viewport(RectF(200, 100, size.width() / scale, size.height() / scale), scale, target, QPoint());
    GLFramebuffer::pushFramebuffer(target.framebuffer());
    const GLfloat color[] = {0.04f, 0.07f, 0.09f, 1.0f};
    glClearBufferfv(GL_COLOR, 0, color);
    const auto before = readPixel(64, 48);
    {
        GPURenderer renderer;
        QVERIFY(renderer.initialize());
        QVERIFY(renderer.prepareTargets(target, viewport));
        const Region region(220, 120, 20, 20);
        QVERIFY(renderer.beginFrame(target, viewport, region, region));
        renderer.endFrame(target, viewport, region, renderer.updateBloom(target));
    }
    // 无粒子时，暗背景穿过导入、Bloom、合成后必须不变，不能随重绘区域出现黑块。
    const auto inside = readPixel(int(30 * scale), size.height() - int(30 * scale));
    const auto outside = readPixel(0, 0);
    GLFramebuffer::popFramebuffer();
    for (int i = 0; i < 3; ++i) {
        QVERIFY2(std::abs(inside[i] - before[i]) < 0.0002f, qPrintable(
            QStringLiteral("channel %1: before=%2 after=%3").arg(i).arg(before[i]).arg(inside[i])));
        QCOMPARE(outside[i], before[i]);
    }
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::backgroundAllocationFailureCanRetry()
{
    const QSize size(128, 96);
    auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
    QVERIFY(texture);
    GLFramebuffer fbo(texture.get());
    QVERIFY(fbo.valid());
    GLFramebuffer wrapper(fbo.handle(), size);
    RenderTarget target(&wrapper, ColorDescription::sRGB);
    const RenderViewport viewport(RectF(0, 0, size.width(), size.height()), 1.0, target, QPoint());
    GLFramebuffer::pushFramebuffer(&wrapper);
    const auto pop = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });

    GPURenderer renderer;
    QVERIFY(renderer.initialize());
    QVERIFY(renderer.prepareTargets(target, viewport));
    const Region region(0, 0, size.width(), size.height());

    // PBO 容量不足，纹理名称分配成功，但像素存储和 FBO 创建失败。
    GLuint unpackBuffer = 0;
    glGenBuffers(1, &unpackBuffer);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpackBuffer);
    glBufferData(GL_PIXEL_UNPACK_BUFFER, 4, nullptr, GL_STREAM_DRAW);
    const bool succeeded = renderer.beginFrame(target, viewport, region, region);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glDeleteBuffers(1, &unpackBuffer);
    QVERIFY(!succeeded);
    QCOMPARE(glGetError(), GLenum(GL_INVALID_OPERATION));
    QVERIFY(renderer.diagnosticStatus().contains(QStringLiteral("bg=0x0")));

    QVERIFY(renderer.beginFrame(target, viewport, region, region));
    renderer.endFrame(target, viewport, region, renderer.updateBloom(target));
    QVERIFY(renderer.diagnosticStatus().contains(QStringLiteral("bg=128x96")));
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::bloomAllocationFailureCanRetry()
{
    const QSize size(128, 96);
    auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
    QVERIFY(texture);
    GLFramebuffer fbo(texture.get());
    QVERIFY(fbo.valid());
    GLFramebuffer::pushFramebuffer(&fbo);
    const auto pop = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
    const auto hdr = std::make_shared<ColorDescription>(Colorimetry::BT709,
        TransferFunction(TransferFunction::gamma22, 0, 320), 80, 0, 320, 320);
    RenderTarget sdrTarget(&fbo, ColorDescription::sRGB);
    RenderTarget hdrTarget(&fbo, hdr);
    const RectF rect(0, 0, size.width(), size.height());
    const RenderViewport sdrView(rect, 1.0, sdrTarget, QPoint());
    const RenderViewport hdrView(rect, 1.0, hdrTarget, QPoint());
    const Region damage(0, 0, size.width(), size.height());
    const GLfloat dark[]{.04f, .05f, .06f, 1};
    const GLfloat backdrop[]{.40f, .42f, .44f, 1};

    GPURenderer renderer;
    QVERIFY(renderer.initialize());
    QVERIFY(renderer.prepareTargets(sdrTarget, sdrView));
    glClearBufferfv(GL_COLOR, 0, dark);
    QVERIFY(renderer.beginFrame(sdrTarget, sdrView, damage, {}));
    const bool sdrBloom = renderer.updateBloom(sdrTarget);
    renderer.endFrame(sdrTarget, sdrView, damage, sdrBloom);
    QVERIFY(!sdrBloom);
    QVERIFY(std::abs(readPixel(64, 48)[0] - dark[0]) < .001f);

    // 用容量不足的 PBO 只让这次金字塔分配失败。
    const Region source(55, 39, 18, 18);
    glClearBufferfv(GL_COLOR, 0, backdrop);
    QVERIFY(renderer.beginFrame(hdrTarget, hdrView, damage, source));
    GLuint unpackBuffer = 0;
    glGenBuffers(1, &unpackBuffer);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpackBuffer);
    glBufferData(GL_PIXEL_UNPACK_BUFFER, 4, nullptr, GL_STREAM_DRAW);
    const bool failedBloom = renderer.updateBloom(hdrTarget);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glDeleteBuffers(1, &unpackBuffer);
    renderer.endFrame(hdrTarget, hdrView, damage, failedBloom);
    QVERIFY(!failedBloom);
    QCOMPARE(glGetError(), GLenum(GL_INVALID_OPERATION));
    QVERIFY(std::abs(readPixel(64, 48)[0] - backdrop[0]) < .001f);

    const auto repaint = [&]() {
        glClearBufferfv(GL_COLOR, 0, backdrop);
        if (!renderer.beginFrame(hdrTarget, hdrView, damage, source)) {
            return false;
        }
        const GLfloat particle[]{3, 3, 3, 0};
        glEnable(GL_SCISSOR_TEST);
        glScissor(55, 39, 18, 18);
        glClearBufferfv(GL_COLOR, 0, particle);
        glDisable(GL_SCISSOR_TEST);
        const bool bloom = renderer.updateBloom(hdrTarget);
        renderer.endFrame(hdrTarget, hdrView, damage, bloom);
        return bloom;
    };
    QVERIFY(!repaint()); // 冷却期间仍复用场景目标。
    QTRY_VERIFY_WITH_TIMEOUT(repaint(), 2000);
    const auto halo = readPixel(54, 48);
    QVERIFY(std::abs(halo[0] - backdrop[0]) > .005f);
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::outputAllocationIsTrackedPerFrame()
{
    const QSize size(128, 96);
    auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
    QVERIFY(texture);
    GLFramebuffer framebuffer(texture.get());
    QVERIFY(framebuffer.valid());
    RenderTarget target(&framebuffer, ColorDescription::sRGB);
    const RenderViewport viewport(RectF(QPointF(), size), 1.0, target, QPoint());
    const Region damage(0, 0, size.width(), size.height());
    GLFramebuffer::pushFramebuffer(&framebuffer);
    const auto pop = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
    const GLfloat background[] = {0.2f, 0.2f, 0.2f, 1.f};
    glClearBufferfv(GL_COLOR, 0, background);

    GPURenderer renderer;
    QVERIFY(renderer.initialize());
    for (int frame = 0; frame < 4; ++frame) {
        // Start with only the particle target. Enable the desktop and Bloom
        // after the output has already rendered, to exercise both lazy allocations.
        const bool skipBackground = frame < 2;
        const Region bloomSource = skipBackground ? Region{} : damage;
        QVERIFY(renderer.prepareTargets(target, viewport));
        QVERIFY(renderer.beginFrame(target, viewport, damage, bloomSource, {}, nullptr,
                                     false, skipBackground));
        const bool bloom = renderer.updateBloom(target);
        renderer.endFrame(target, viewport, damage, bloom);
        QCOMPARE(renderer.frameAllocatedTargets(), frame == 0 || frame == 2);
    }
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::particleClearTracksPreviousFootprint()
{
    const QSize size(768, 480);
    auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
    QVERIFY(texture);
    GLFramebuffer framebuffer(texture.get());
    QVERIFY(framebuffer.valid());
    RenderTarget target(&framebuffer, ColorDescription::sRGB);
    const RenderViewport viewport(RectF(QPointF(), size), 1.0, target, QPoint());
    const Region output(Rect(QPoint(), size));
    GLFramebuffer::pushFramebuffer(&framebuffer);
    const auto pop = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
    glViewport(0, 0, size.width(), size.height());
    const GLfloat background[4]{};
    glClearBufferfv(GL_COLOR, 0, background);
    const auto drawMarker = [&](const Rect &area) {
        const GLfloat marker[]{4.0f, 2.0f, 1.0f, 1.0f};
        glEnable(GL_SCISSOR_TEST);
        glScissor(area.x(), size.height() - area.bottom(), area.width(), area.height());
        glClearBufferfv(GL_COLOR, 0, marker);
        glDisable(GL_SCISSOR_TEST);
    };
    const auto red = [&](const Rect &area) {
        return readPixel(area.x(), size.height() - area.y() - 1)[0];
    };
    GPURenderer renderer;
    QVERIFY(renderer.initialize());
    QVERIFY(renderer.prepareTargets(target, viewport));
    const Rect left(20, 24, 20, 16);
    const Rect right(640, 350, 24, 20);
    QVERIFY(renderer.beginFrame(target, viewport, output, Region(left), Region(right), nullptr, false, true));
    QVERIFY(renderer.diagnosticStatus().contains(QStringLiteral(":clear_px=0:clear_rects=0")));
    drawMarker(left);
    const bool bloom = renderer.updateBloom(target);
    drawMarker(right);
    renderer.endFrame(target, viewport, output, bloom);

    // An application repaint reuses both the pre-Bloom and post-Bloom pixels.
    QVERIFY(renderer.beginFrame(target, viewport, output, {}, {}, nullptr, true, true));
    QCOMPARE(red(left), 4.0f);
    QCOMPARE(red(right), 4.0f);
    QVERIFY(renderer.diagnosticStatus().contains(QStringLiteral(":clear_px=0:clear_rects=0")));
    renderer.endFrame(target, viewport, output, renderer.updateBloom(target));

    const Rect middleLeft(320, 190, 20, 20);
    const Rect middleRight(345, 190, 20, 20);
    const Region compact = Region(middleLeft).united(middleRight);
    QVERIFY(renderer.beginFrame(target, viewport, output, compact, {}, nullptr, false, true));
    QCOMPARE(red(left), 0.0f);
    QCOMPARE(red(right), 0.0f);
    QCOMPARE(red(middleLeft), 0.0f);
    QVERIFY(renderer.diagnosticStatus().contains(QStringLiteral(":clear_px=968:clear_rects=2")));
    drawMarker(middleLeft);
    drawMarker(middleRight);
    renderer.endFrame(target, viewport, output, renderer.updateBloom(target));

    QVERIFY(renderer.beginFrame(target, viewport, output, {}, {}, nullptr, false, true));
    QCOMPARE(red(middleLeft), 0.0f);
    QCOMPARE(red(middleRight), 0.0f);
    QVERIFY(renderer.diagnosticStatus().contains(QStringLiteral(":clear_px=1034:clear_rects=1")));
    renderer.endFrame(target, viewport, output, renderer.updateBloom(target));
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::outputTargetsReleaseIndependently()
{
    struct TestOutput : BackendOutput {
        std::expected<void, OutputError> testPresentation(const std::shared_ptr<OutputFrame> &) override
        {
            return {};
        }
        std::expected<void, OutputError> present(const QList<OutputLayer *> &,
                                                  const std::shared_ptr<OutputFrame> &) override
        {
            return {};
        }
    };
    TestOutput firstBackend;
    TestOutput secondBackend;
    const LogicalOutput first(&firstBackend);
    const LogicalOutput second(&secondBackend);
    GPURenderer renderer;
    const auto prepare = [&renderer](const LogicalOutput &output, const QSize &size) {
        GLFramebuffer framebuffer(0, size);
        RenderTarget target(&framebuffer, ColorDescription::sRGB);
        const RenderViewport viewport(RectF(0, 0, size.width(), size.height()), 1.0, target, QPoint());
        return renderer.prepareTargets(target, viewport, &output);
    };

    QVERIFY(prepare(first, QSize(128, 96)));
    QVERIFY(prepare(second, QSize(96, 64)));
    QVERIFY(prepare(first, QSize(160, 100)));
    const auto resized = renderer.diagnosticStatus();
    QVERIFY(!resized.contains(QStringLiteral("hdr=128x96")));
    QVERIFY(resized.contains(QStringLiteral("hdr=160x100")));
    QVERIFY(resized.contains(QStringLiteral("hdr=96x64")));

    QVERIFY(renderer.invalidateOutput(&second));
    QVERIFY(!renderer.invalidateOutput(&second));
    renderer.releaseInvalidatedTargets();
    const auto removed = renderer.diagnosticStatus();
    QVERIFY(!removed.contains(QStringLiteral("hdr=96x64")));
    QVERIFY(removed.contains(QStringLiteral("hdr=160x100")));
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::gpuResourcesFollowEglContext()
{
    auto second = EglContext::create(m_display.get(), EGL_NO_CONFIG_KHR, nullptr);
    QVERIFY(second);
    const auto restore = qScopeGuard([&]() {
        second.reset();
        (void)m_context->makeCurrent();
    });
    QVERIFY(!second->isCompatibleWith(m_context.get()));
    GpuRendererCache cache;
    const auto paint = [](GPURenderer &renderer, const QSize &size) {
        auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
        QVERIFY(texture);
        GLFramebuffer fbo(texture.get());
        QVERIFY(fbo.valid());
        RenderTarget target(&fbo, ColorDescription::sRGB);
        const RenderViewport viewport(RectF(0, 0, size.width(), size.height()), 1.0, target, QPoint());
        GLFramebuffer::pushFramebuffer(&fbo);
        const auto pop = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
        const GLfloat dark[]{.04f, .05f, .06f, 1};
        glClearBufferfv(GL_COLOR, 0, dark);
        const Region region(0, 0, size.width(), size.height());
        QVERIFY(renderer.prepareTargets(target, viewport));
        QVERIFY(renderer.beginFrame(target, viewport, region, {}));
        renderer.endFrame(target, viewport, region, renderer.updateBloom(target));
        QVERIFY(std::abs(readPixel(16, 16)[0] - dark[0]) < .001f);
        QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
    };

    QVERIFY(m_context->makeCurrent());
    auto *firstEntry = cache.current();
    QVERIFY(firstEntry && firstEntry->ready);
    paint(firstEntry->renderer, QSize(64, 64));
    QVERIFY(second->makeCurrent());
    auto *secondEntry = cache.current();
    QVERIFY(secondEntry && secondEntry->ready);
    QVERIFY(firstEntry != secondEntry);
    paint(secondEntry->renderer, QSize(96, 64));
    QVERIFY(firstEntry->renderer.diagnosticStatus().contains(QStringLiteral("hdr=64x64")));
    QVERIFY(secondEntry->renderer.diagnosticStatus().contains(QStringLiteral("hdr=96x64")));

    // 在第二个上下文触发失效，两个上下文的资源都应在各自的归属中释放。
    cache.invalidateOutput(nullptr);
    QCOMPARE(EglContext::currentContext(), second.get());
    QVERIFY(!cache.diagnosticStatus().contains(QStringLiteral(":hdr=")));
    paint(secondEntry->renderer, QSize(96, 64));
    QVERIFY(m_context->makeCurrent());
    QCOMPARE(cache.current(), firstEntry);
    paint(firstEntry->renderer, QSize(64, 64));
    cache.releaseDevice(nullptr);
    QCOMPARE(EglContext::currentContext(), m_context.get());
    QVERIFY(!cache.ready());
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::failedGpuContextIsReleasedOnReplacement()
{
    auto failed = EglContext::create(m_display.get(), EGL_NO_CONFIG_KHR, nullptr);
    QVERIFY(failed);
    QVERIFY(failed->makeCurrent());
    const auto restore = qScopeGuard([this] { (void)m_context->makeCurrent(); });
    GpuRendererCache cache;
    auto *original = cache.current();
    QVERIFY(original && original->ready);
    failed->setFailed();
    QVERIFY(!cache.current());
    std::weak_ptr<EglContext> old = failed;
    failed.reset();

    QVERIFY(m_context->makeCurrent());
    const QSize size(64, 64);
    auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
    QVERIFY(texture);
    GLFramebuffer fbo(texture.get());
    QVERIFY(fbo.valid());
    GLFramebuffer::pushFramebuffer(&fbo);
    const auto pop = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
    auto *replacement = cache.current();
    QVERIFY(replacement && replacement->ready);
    QVERIFY(old.expired());
    QCOMPARE(EglContext::currentContext(), m_context.get());
    QCOMPARE(GLFramebuffer::currentFramebuffer(), &fbo);
    RenderTarget target(&fbo, ColorDescription::sRGB);
    const RenderViewport viewport(RectF(0, 0, size.width(), size.height()), 1.0, target, QPoint());
    const Region region(0, 0, size.width(), size.height());
    const GLfloat dark[]{.04f, .05f, .06f, 1};
    glClearBufferfv(GL_COLOR, 0, dark);
    auto &renderer = replacement->renderer;
    QVERIFY(renderer.prepareTargets(target, viewport));
    QVERIFY(renderer.beginFrame(target, viewport, region, {}));
    renderer.endFrame(target, viewport, region, renderer.updateBloom(target));
    QVERIFY(std::abs(readPixel(16, 16)[0] - dark[0]) < .001f);
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::brightSourceProducesBloom_data()
{
    QTest::addColumn<bool>("beforeBloom");
    QTest::newRow("UIAlwaysVisible") << true;
    QTest::newRow("LetterBox") << false;
}

void GpuTests::brightSourceProducesBloom()
{
    QFETCH(bool, beforeBloom);
    const QSize size(128, 96);
    auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
    QVERIFY(texture);
    GLFramebuffer fbo(texture.get());
    QVERIFY(fbo.valid());
    const auto cd = std::make_shared<ColorDescription>(Colorimetry::BT709,
        TransferFunction(TransferFunction::gamma22, 0, 80), 80, 0, 80, 80);
    RenderTarget target(&fbo, cd);
    RenderViewport viewport(RectF(0, 0, 128, 96), 1.0, target, QPoint());
    GLFramebuffer::pushFramebuffer(&fbo);
    const GLfloat black[] = {0, 0, 0, 1};
    glClearBufferfv(GL_COLOR, 0, black);
    {
        GPURenderer renderer;
        QVERIFY(renderer.initialize());
        QVERIFY(renderer.prepareTargets(target, viewport));
        const Region output(0, 0, 128, 96);
        const Region source(56, 40, 16, 16);
        QVERIFY(renderer.beginFrame(target, viewport, output, beforeBloom ? source : Region()));
        const auto drawBrightSource = [] {
            glEnable(GL_SCISSOR_TEST);
            glScissor(56, 40, 16, 16);
            const GLfloat bright[] = {4, 2, 1, 1};
            glClearBufferfv(GL_COLOR, 0, bright);
            glDisable(GL_SCISSOR_TEST);
        };
        if (beforeBloom) {
            drawBrightSource();
        }
        const bool bloomOk = renderer.updateBloom(target);
        if (!beforeBloom) {
            drawBrightSource();
        }
        renderer.endFrame(target, viewport, output, bloomOk);
    }
    const auto halo = readPixel(54, 48); // 亮源几何以外，只能由辉光照亮。
    const auto core = readPixel(64, 48);
    GLFramebuffer::popFramebuffer();
    QVERIFY(core[0] > .99f);
    if (beforeBloom) {
        QVERIFY2(halo[0] > .01f, "UIAlwaysVisible 亮源外应有辉光");
    } else {
        QVERIFY2(halo[0] < .001f, "LetterBox 亮源不应进入辉光金字塔");
    }
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::movingBloomMatchesFullRepaint_data()
{
    QTest::addColumn<QSize>("size");
    QTest::addColumn<double>("scale");
    QTest::addColumn<int>("transform");
    QTest::addColumn<bool>("direct");
    QTest::addColumn<int>("transfer");
    const int sdr = int(TransferFunction::gamma22);
    QTest::newRow("even") << QSize(640, 360) << 1.0 << int(OutputTransform::Normal) << true << sdr;
    QTest::newRow("odd") << QSize(641, 359) << 1.0 << int(OutputTransform::Normal) << true << sdr;
    QTest::newRow("portrait") << QSize(360, 640) << 1.0 << int(OutputTransform::Normal) << true << sdr;
    QTest::newRow("short-side") << QSize(1024, 64) << 1.0 << int(OutputTransform::Normal) << true << sdr;
    QTest::newRow("fractional") << QSize(641, 359) << 1.6 << int(OutputTransform::Normal) << true << sdr;
    QTest::newRow("fractional-rotated") << QSize(641, 359) << 1.25 << int(OutputTransform::Rotate90) << true << sdr;
    QTest::newRow("fractional-blit") << QSize(641, 359) << 1.25 << int(OutputTransform::Normal) << false << sdr;
    QTest::newRow("hdr-pq") << QSize(1280, 719) << 1.0 << int(OutputTransform::Normal) << true
        << int(TransferFunction::PerceptualQuantizer);
    QTest::newRow("hdr-hlg-rotated") << QSize(641, 359) << 1.25 << int(OutputTransform::Rotate90) << true
        << int(TransferFunction::HLG);
}

void GpuTests::movingBloomMatchesFullRepaint()
{
    QFETCH(QSize, size);
    QFETCH(double, scale);
    QFETCH(int, transform);
    QFETCH(bool, direct);
    QFETCH(int, transfer);
    const OutputTransform rotation{OutputTransform::Kind(transform)};
    const QSize deviceSize = rotation.map(size);
    const RectF outputRect(QPointF(-211, 37), QSizeF(deviceSize) / scale);
    const Rect output = outputRect.roundedOut();
    const auto atOutput = [&](QRect rect) {
        return rect.translated(output.topLeft());
    };
    const bool hdr = transfer != int(TransferFunction::gamma22);
    const double peak = hdr ? 1000.0 : 80.0;
    const auto cd = std::make_shared<ColorDescription>(hdr ? Colorimetry::BT2020 : Colorimetry::BT709,
        TransferFunction(TransferFunction::Type(transfer), 0, peak), 80, 0, 80, peak);
    // Reference redraws the whole scene. The second run preserves all pixels outside
    // damage, as KWin does. A moving/disappearing source must leave the same image.
    const int w = output.width();
    const int h = output.height();
    const std::array<QRect, 7> sources{{atOutput(QRect(w/8, h/6, 16, 16)),
        atOutput(QRect(w/8+15, h/6+7, 16, 16)),
        atOutput(QRect(w/2, h/2, 16, 16)),
        atOutput(QRect(w-12, h-12, 15, 15)), {}, {}, {}}};
    const QRect secondSource = atOutput(QRect(3*w/4, h/8, 14, 14));
    const std::array<QRect, sources.size()> postBloom{{{}, {},
        atOutput(QRect(w/4, h/4, 8, 8)), {},
        atOutput(QRect(w-35, h-35, 8, 8)), atOutput(QRect(w/2, 5, 8, 8)), {}}};
    std::array<std::vector<float>, sources.size()> reference;
    const GLfloat background[]{.04f, .06f, .08f, 1};
    const GLfloat bright[]{4, 2, 1, 1};
    const GLfloat triangle[]{.4f, .8f, 1.2f, 1};
    const auto clearRect = [](const Rect &rect, int height, const GLfloat *color) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(rect.x(), height - rect.bottom(), rect.width(), rect.height());
        glClearBufferfv(GL_COLOR, 0, color);
        glDisable(GL_SCISSOR_TEST);
    };
    for (bool partial : {false, true}) {
        auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
        texture->setContentTransform(rotation);
        GLFramebuffer fbo(texture.get());
        QVERIFY(fbo.valid());
        GLFramebuffer wrapper(fbo.handle(), size);
        RenderTarget target(direct ? &fbo : &wrapper, cd);
        RenderViewport viewport(outputRect, scale, target, QPoint());
        const auto sceneRect = [&](const QRect &logical) {
            const Rect grid = viewport.scaledRenderRect();
            const Rect relative = RectF(logical).scaled(scale).rounded().translated(-grid.topLeft());
            return relative.scaled(double(deviceSize.width()) / grid.width(),
                                   double(deviceSize.height()) / grid.height()).rounded()
                           .intersected(Rect(QPoint(), deviceSize));
        };
        GLFramebuffer::pushFramebuffer(&fbo);
        const auto popFramebuffer = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
        glViewport(0, 0, size.width(), size.height());
        glClearBufferfv(GL_COLOR, 0, background);
        {
            GPURenderer renderer;
            QVERIFY(renderer.initialize());
            QVERIFY(renderer.prepareTargets(target, viewport));
            Region previous;
            for (std::size_t frame = 0; frame < sources.size(); ++frame) {
                const QRect source = sources[frame];
                Region sourceRegion{Rect(source)};
                if (frame == 2) {
                    sourceRegion += Rect(secondSource);
                }
                const QRect post = postBloom[frame];
                const Region postDamage = post.isEmpty() ? Region()
                    : Region(Rect(post).grownBy(QMargins(1, 1, 1, 1)).intersected(output));
                Region damage = partial ? postDamage : Region(output);
                if (partial) {
                    damage += GPURenderer::bloomCompositeRegion(sourceRegion, outputRect, scale, deviceSize)
                        .intersected(output);
                    for (const Rect &rect : sourceRegion.rects()) {
                        damage += rect.grownBy(QMargins(1, 1, 1, 1)).intersected(output);
                    }
                }
                const Region repaint = damage.united(previous);
                for (const Rect &rect : repaint.rects()) {
                    clearRect(rotation.map(sceneRect(QRect(rect)), deviceSize), size.height(), background);
                }
                QVERIFY(renderer.beginFrame(target, viewport, damage, partial ? sourceRegion : Region(output), postDamage));
                if (partial && frame == 4) {
                    // The old halo is cleared, and only the post-Bloom triangle
                    // needs fresh background for the final composite.
                    const auto imported = QRegularExpression(QStringLiteral("import_px=([0-9]+)"))
                                              .match(renderer.diagnosticStatus());
                    QVERIFY(imported.hasMatch());
                    const Rect device = sceneRect(QRect(postDamage.boundingRect()));
                    QCOMPARE(imported.captured(1).toLongLong(), qint64(device.width()) * device.height());
                }
                for (const Rect &rect : sourceRegion.rects()) {
                    clearRect(sceneRect(QRect(rect)), deviceSize.height(), bright);
                }
                const bool bloomOk = renderer.updateBloom(target);
                if (!post.isEmpty()) {
                    clearRect(sceneRect(post), deviceSize.height(), triangle);
                }
                renderer.endFrame(target, viewport, damage, bloomOk);
                std::vector<float> pixels(std::size_t(size.width()) * size.height() * 4);
                glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_FLOAT, pixels.data());
                if (!partial) {
                    reference[frame] = std::move(pixels);
                } else {
                    float maxError = 0;
                    std::size_t maxIndex = 0;
                    for (std::size_t i = 0; i < pixels.size(); ++i) {
                        if (const float error = std::abs(pixels[i] - reference[frame][i]); error > maxError) {
                            maxError = error;
                            maxIndex = i;
                        }
                    }
                    QVERIFY2(maxError < .002f, qPrintable(QStringLiteral("frame=%1 maxError=%2 pixel=(%3,%4)")
                        .arg(frame).arg(maxError).arg((maxIndex/4)%size.width()).arg((maxIndex/4)/size.width())));
                }
                previous = damage;
            }
        }
    }
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::trailBloomBoundsMatchFullSource_data()
{
    QTest::addColumn<double>("scale");
    QTest::addColumn<int>("transform");
    QTest::addColumn<bool>("rgba8");
    QTest::newRow("normal") << 1.0 << int(OutputTransform::Normal) << false;
    QTest::newRow("fractional") << 1.6 << int(OutputTransform::Normal) << false;
    QTest::newRow("rotated-fractional") << 1.25 << int(OutputTransform::Rotate90) << false;
    QTest::newRow("RGBA8") << 1.25 << int(OutputTransform::Normal) << true;
}

void GpuTests::trailBloomBoundsMatchFullSource()
{
    QFETCH(double, scale);
    QFETCH(int, transform);
    QFETCH(bool, rgba8);
    const QSize size = rgba8 ? QSize(640, 360) : QSize(641, 359);
    const OutputTransform rotation{OutputTransform::Kind(transform)};
    const QSize deviceSize = rotation.map(size);
    const RectF outputRect(rgba8 ? QPointF(-200, 40) : QPointF(-211, 37), QSizeF(deviceSize) / scale);
    const Rect output = outputRect.roundedOut();
    const auto color = std::make_shared<ColorDescription>(Colorimetry::BT709,
        TransferFunction(TransferFunction::gamma22, 0, 80), 80, 0, 80, 80);
    auto texture = baclickfx::allocateTexture(rgba8 ? GL_RGBA8 : GL_RGBA16F, size);
    QVERIFY(texture);
    texture->setContentTransform(rotation);
    GLFramebuffer fbo(texture.get());
    QVERIFY(fbo.valid());
    const RenderTarget target(&fbo, color);
    const RenderViewport viewport(outputRect, scale, target, QPoint());
    auto trail = baclickfx::buildSubsystemMap(1, 1, outputRect.height(), outputRect.width()).trail;
    trail.hdrGain = 12;
    GLFramebuffer::pushFramebuffer(&fbo);
    const auto popFramebuffer = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
    glViewport(0, 0, size.width(), size.height());
    const GLfloat background[]{.15f, .28f, .37f, 1};
    const GLfloat white[]{1, 1, 1, 1};
    std::array<std::vector<float>, 3> reference;
    for (bool tight : {false, true}) {
        GPURenderer renderer;
        QVERIFY(renderer.initialize());
        QVERIFY(renderer.prepareTargets(target, viewport));
        for (std::size_t frame = 0; frame < reference.size(); ++frame) {
            glClearBufferfv(GL_COLOR, 0, background);
            glEnable(GL_SCISSOR_TEST);
            glScissor(0, 0, size.width() / 5, size.height());
            glClearBufferfv(GL_COLOR, 0, white);
            glDisable(GL_SCISSOR_TEST);

            TrailStream stream;
            if (frame < 2) {
                // Include caps, sharp turns, a pen-up, and samples created at a different output scale.
                const QPointF origin = outputRect.topLeft() + QPointF(18, outputRect.height() / 3 + 42 * frame);
                QPointF from = origin;
                stream.beginStroke(from, trail.worldUnitPx);
                for (int i = 1; i <= 29; ++i) {
                    const QPointF to = origin + QPointF(i * 7, 30 * std::sin(.31 * i));
                    stream.addSegment(from, to, trail.worldUnitPx * (i < 12 ? 1.0 : 1.6));
                    from = to;
                }
                from = origin + QPointF(44, 30);
                stream.beginStroke(from, trail.worldUnitPx);
                stream.addSegment(from, from + QPointF(-25, 18), trail.worldUnitPx);
            }
            const auto strokes = buildTrailStrokes(stream, trail);
            QList<QRect> bounds;
            for (const StrokeData &stroke : strokes) {
                appendTrailBloomBounds(stroke, bounds);
            }
            QList<Rect> rects;
            for (const QRect &rect : bounds) {
                rects.append(Rect(rect));
            }
            const Region source = Region::fromUnsortedRects(rects);
            if (frame < 2) {
                QVERIFY(!source.isEmpty());
            }
            QVERIFY(renderer.beginFrame(target, viewport, output, tight ? source : Region(output)));
            renderer.renderTrail(strokes, trail, outputRect.topLeft());
            const bool bloomOk = renderer.updateBloom(target);
            QVERIFY(bloomOk);
            renderer.endFrame(target, viewport, output, bloomOk);

            std::vector<float> pixels(std::size_t(size.width()) * size.height() * 4);
            if (rgba8) {
                std::vector<unsigned char> bytes(pixels.size());
                glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_UNSIGNED_BYTE, bytes.data());
                std::transform(bytes.begin(), bytes.end(), pixels.begin(), [](unsigned char value) {
                    return value / 255.0f;
                });
            } else {
                glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_FLOAT, pixels.data());
            }
            if (!tight) {
                reference[frame] = std::move(pixels);
                continue;
            }
            float maxDelta = 0;
            for (std::size_t i = 0; i < pixels.size(); ++i) {
                maxDelta = std::max(maxDelta, std::abs(pixels[i] - reference[frame][i]));
            }
            const float tolerance = rgba8 ? 1.0f / 255.0f + 1e-6f : .001f;
            QVERIFY2(maxDelta <= tolerance, qPrintable(QStringLiteral("frame=%1 maxDelta=%2").arg(frame).arg(maxDelta)));
        }
    }
    QVERIFY(reference.front() != reference.back());
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::overlayOnlyWritesDesktopDamage_data()
{
    QTest::addColumn<int>("transform");
    QTest::addColumn<double>("scale");
    QTest::addColumn<bool>("reuseBloom");
    QTest::newRow("cached-normal") << int(OutputTransform::Normal) << 1.0 << true;
    QTest::newRow("cached-fractional-rotated") << int(OutputTransform::Rotate90) << 1.25 << true;
    QTest::newRow("fresh-normal") << int(OutputTransform::Normal) << 1.0 << false;
    QTest::newRow("fresh-fractional-rotated") << int(OutputTransform::Rotate90) << 1.25 << false;
}

void GpuTests::overlayOnlyWritesDesktopDamage()
{
    QFETCH(int, transform);
    QFETCH(double, scale);
    QFETCH(bool, reuseBloom);
    const QSize size(320, 240);
    const OutputTransform rotation{OutputTransform::Kind(transform)};
    const QSize sceneSize = rotation.map(size);
    const RectF outputRect(QPointF(-40, 88), QSizeF(sceneSize) / scale);
    const Region output(outputRect.roundedOut());
    const auto color = std::make_shared<ColorDescription>(Colorimetry::BT709,
        TransferFunction(TransferFunction::gamma22, 0, 80), 80, 0, 80, 80);
    auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
    QVERIFY(texture);
    texture->setContentTransform(rotation);
    GLFramebuffer fbo(texture.get());
    QVERIFY(fbo.valid());
    const RenderTarget target(&fbo, color);
    const RenderViewport viewport(outputRect, scale, target, QPoint());
    const GLfloat background[]{.08f, .12f, .18f, 1};
    const GLfloat bright[]{6, 4, 2, 1};
    const auto clearRect = [](const Rect &rect, int height, const GLfloat *value) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(rect.x(), height - rect.bottom(), rect.width(), rect.height());
        glClearBufferfv(GL_COLOR, 0, value);
        glDisable(GL_SCISSOR_TEST);
    };
    const Rect source(96, 104, 24, 24);
    const auto logicalSource = viewport.mapFromDeviceCoordinatesAligned(source);
    // The two damaged islands cover the bright source and part of its halo.
    const Region damage = Region(86, 99, 46, 37).united(Rect(133, 94, 12, 11));
    const Rect untouched = rotation.map(Rect(141, 119, 7, 6), sceneSize);

    GLFramebuffer::pushFramebuffer(&fbo);
    const auto pop = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
    glViewport(0, 0, size.width(), size.height());
    glClearBufferfv(GL_COLOR, 0, background);
    GPURenderer renderer;
    QVERIFY(renderer.initialize());
    QVERIFY(renderer.prepareTargets(target, viewport));
    QVERIFY(renderer.beginFrame(target, viewport, output, logicalSource));
    clearRect(source, sceneSize.height(), bright);
    QVERIFY(renderer.updateBloom(target));
    renderer.endFrame(target, viewport, output, true);

    // KWin repainted the damage. A sentinel outside both islands must
    // survive either kind of overlay draw unchanged.
    const GLfloat sentinel[]{.125f, .25f, .5f, 1};
    clearRect(untouched, size.height(), sentinel);
    const std::size_t elements = std::size_t(size.width()) * size.height() * 4;
    std::vector<float> expected(elements), actual(elements);
    glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_FLOAT, expected.data());
    Region outputDamage;
    for (const Rect &rect : damage.rects()) {
        const Rect mapped = rotation.map(rect, sceneSize);
        outputDamage += mapped;
        clearRect(mapped, size.height(), background);
    }
    if (reuseBloom) {
        QVERIFY(!renderer.recomposeCachedFrame(target, viewport, nullptr, output, damage, true));
        QVERIFY(renderer.recomposeCachedFrame(target, viewport, nullptr, output, damage, false));
        QVERIFY(renderer.reusesParticleLayer());
        QVERIFY(!renderer.frameAllocatedTargets());
        QVERIFY(renderer.diagnosticStatus().contains(QStringLiteral(":import_px=1834:")));
    } else {
        QVERIFY(renderer.beginFrame(target, viewport, output, logicalSource, {}, &damage));
        const GLfloat brighter[]{12, 8, 4, 1};
        clearRect(source, sceneSize.height(), brighter);
        QVERIFY(renderer.updateBloom(target));
        renderer.endFrame(target, viewport, output, true);
    }
    glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_FLOAT, actual.data());
    float maxDiff = 0;
    for (std::size_t i = 0; i < elements; ++i) {
        if (!reuseBloom) {
            const auto pixel = int(i / 4);
            const auto coord = QPoint(pixel % size.width(), size.height() - pixel / size.width() - 1);
            if (outputDamage.contains(coord)) {
                continue;
            }
        }
        maxDiff = std::max(maxDiff, std::abs(expected[i] - actual[i]));
    }
    QVERIFY2(maxDiff <= .001f, qPrintable(QString::number(maxDiff)));
    QVERIFY(!glIsEnabled(GL_SCISSOR_TEST));
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::hdrToSdrClearsPreviousGlow()
{
    const QSize size(128, 96);
    auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
    QVERIFY(texture);
    GLFramebuffer fbo(texture.get());
    QVERIFY(fbo.valid());
    const auto hdr = std::make_shared<ColorDescription>(Colorimetry::BT709,
        TransferFunction(TransferFunction::gamma22, 0, 320), 80, 0, 320, 320);
    const auto sdr = std::make_shared<ColorDescription>(Colorimetry::BT709,
        TransferFunction(TransferFunction::gamma22, 0, 80), 80, 0, 80, 80);
    RenderTarget hdrTarget(&fbo, hdr);
    RenderTarget sdrTarget(&fbo, sdr);
    const RectF rect(0, 0, size.width(), size.height());
    const RenderViewport hdrView(rect, 1.0, hdrTarget, QPoint());
    const RenderViewport sdrView(rect, 1.0, sdrTarget, QPoint());
    GLFramebuffer::pushFramebuffer(&fbo);
    const auto pop = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
    GPURenderer renderer;
    QVERIFY(renderer.initialize());

    const Region output(0, 0, size.width(), size.height());
    const Region source(37, 37, 22, 22);
    const GLfloat backdrop[]{.40f, .42f, .44f, 1};
    const GLfloat particle[]{4, 2, 2, 0};
    glViewport(0, 0, size.width(), size.height());
    glClearBufferfv(GL_COLOR, 0, backdrop);
    QVERIFY(renderer.prepareTargets(hdrTarget, hdrView));
    QVERIFY(renderer.beginFrame(hdrTarget, hdrView, output, source));
    glEnable(GL_SCISSOR_TEST);
    glScissor(37, 37, 22, 22);
    glClearBufferfv(GL_COLOR, 0, particle);
    glDisable(GL_SCISSOR_TEST);
    const bool hdrBloom = renderer.updateBloom(hdrTarget);
    QVERIFY(hdrBloom);
    renderer.endFrame(hdrTarget, hdrView, output, hdrBloom);
    QVERIFY(std::abs(readPixel(60, 48)[0] - backdrop[0]) > .005f);

    // 复用同尺寸目标。SDR 帧只合成一块小区域，且仍然没有 Bloom 前的粒子。
    const GLfloat dark[]{.04f, .05f, .06f, 1};
    glClearBufferfv(GL_COLOR, 0, dark);
    const Region damage(60, 44, 8, 8);
    QVERIFY(renderer.prepareTargets(sdrTarget, sdrView));
    QVERIFY(renderer.beginFrame(sdrTarget, sdrView, damage, {}));
    const bool sdrBloom = renderer.updateBloom(sdrTarget);
    QVERIFY(sdrBloom);
    renderer.endFrame(sdrTarget, sdrView, damage, sdrBloom);
    const auto pixel = readPixel(64, 48);
    for (int channel = 0; channel < 3; ++channel) {
        QVERIFY(std::abs(pixel[channel] - dark[channel]) < .001f);
    }
}

void GpuTests::wideGamutDesktopPreserved_data()
{
    QTest::addColumn<bool>("p3");
    QTest::newRow("P3") << true;
    QTest::newRow("BT2020") << false;
}

void GpuTests::wideGamutDesktopPreserved()
{
    QFETCH(bool, p3);
    const QSize size(128, 96);
    auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
    QVERIFY(texture);
    GLFramebuffer fbo(texture.get());
    QVERIFY(fbo.valid());
    const auto color = std::make_shared<ColorDescription>(
        p3 ? Colorimetry::DisplayP3 : Colorimetry::BT2020,
        TransferFunction(TransferFunction::gamma22, 0, 80), 80, 0, 80, 80);
    RenderTarget target(&fbo, color);
    const RenderViewport viewport(RectF(0, 0, size.width(), size.height()), 1.0, target, QPoint());
    const Region output(0, 0, size.width(), size.height());
    const Region damage(64, 0, 8, size.height());
    GLFramebuffer::pushFramebuffer(&fbo);
    const auto pop = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
    const GLfloat dark[]{.04f, .05f, .06f, 1};
    const GLfloat red[]{1, 0, 0, 1};
    std::vector<float> reference;
    for (bool full : {true, false}) {
        glClearBufferfv(GL_COLOR, 0, dark);
        glEnable(GL_SCISSOR_TEST);
        glScissor(0, 0, 64, size.height());
        glClearBufferfv(GL_COLOR, 0, red);
        glDisable(GL_SCISSOR_TEST);
        GPURenderer renderer;
        QVERIFY(renderer.initialize());
        QVERIFY(renderer.prepareTargets(target, viewport));
        QVERIFY(renderer.beginFrame(target, viewport, full ? output : damage, full ? output : Region()));
        // 饱和的桌面内容在无粒子的区域保持原样。
        const bool bloom = renderer.updateBloom(target);
        renderer.endFrame(target, viewport, full ? output : damage, bloom);
        QCOMPARE(bloom, full);
        QVERIFY(std::abs(readPixel(64, 48)[0] - dark[0]) < .001f);
        std::vector<float> pixels(std::size_t(8 * size.height() * 4));
        glReadPixels(64, 0, 8, size.height(), GL_RGBA, GL_FLOAT, pixels.data());
        if (full) {
            reference = std::move(pixels);
        } else {
            QCOMPARE(pixels, reference);
        }
    }
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::incrementalDesktopBloomMatchesFullRepaint_data()
{
    QTest::addColumn<int>("transfer");
    QTest::addColumn<int>("transform");
    QTest::addColumn<double>("scale");
    QTest::addColumn<bool>("direct");
    QTest::newRow("HDR-PQ") << int(TransferFunction::PerceptualQuantizer) << int(OutputTransform::Normal) << 1.0 << true;
    QTest::newRow("HDR-HLG-rotated-fractional") << int(TransferFunction::HLG) << int(OutputTransform::Rotate90) << 1.25 << true;
    QTest::newRow("HDR-PQ-blit-fractional") << int(TransferFunction::PerceptualQuantizer) << int(OutputTransform::Normal) << 1.6 << false;
    QTest::newRow("P3-SDR") << int(TransferFunction::gamma22) << int(OutputTransform::Normal) << 1.0 << true;
}

void GpuTests::incrementalDesktopBloomMatchesFullRepaint()
{
    QFETCH(int, transfer);
    QFETCH(int, transform);
    QFETCH(double, scale);
    QFETCH(bool, direct);
    const QSize size(641, 359);
    const auto rotation = OutputTransform(OutputTransform::Kind(transform));
    const QSize scene = rotation.map(size);
    const QRectF outputRect(QPointF(-101, 37), QSizeF(scene) / scale);
    const bool sdr = transfer == int(TransferFunction::gamma22);
    const auto color = std::make_shared<ColorDescription>(sdr ? Colorimetry::DisplayP3 : Colorimetry::BT2020,
        TransferFunction(TransferFunction::Type(transfer), 0, sdr ? 80 : 1000), 80, 0, 80, 80);
    const Region fullOutput(RectF(outputRect).roundedOut());
    const Rect overlay(scene.width() / 2 - 80, scene.height() / 2 - 48, 160, 96);
    const Rect highlightA(overlay.x() + 8, overlay.y() + 20, 43, 9);
    const Rect highlightB(overlay.x() + 47, overlay.y() + 22, 45, 17);
    const Rect unrelatedHighlight(overlay.right() + 3, overlay.y() + 5, 45, 52);
    const Rect triangle(overlay.x() + 65, overlay.y() + 60, 7, 7);
    const GLfloat dark[]{.12f, .1f, .08f, 1};
    const GLfloat highlight[]{sdr ? 1.f : .74f, sdr ? 0.f : .66f, .06f, 1};
    const GLfloat particle[]{4.f, 2.f, 1.f, .35f};
    const GLfloat postBloom[]{.5f, 1.f, 2.f, 1};
    const auto clearRect = [](const Rect &rect, int height, const GLfloat *rgba) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(rect.x(), height - rect.bottom(), rect.width(), rect.height());
        glClearBufferfv(GL_COLOR, 0, rgba);
        glDisable(GL_SCISSOR_TEST);
    };
    constexpr int frameCount = 9;
    std::array<std::vector<float>, frameCount> reference;
    const qint64 outputPixels = qint64(scene.width()) * scene.height();
    qint64 largestLocalImport = 0;
    float maxPixelError = 0.0f;
    for (bool incremental : {false, true}) {
        auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
        QVERIFY(texture);
        texture->setContentTransform(rotation);
        GLFramebuffer fbo(texture.get());
        QVERIFY(fbo.valid());
        GLFramebuffer wrapper(fbo.handle(), size);
        const RenderTarget target(direct ? &fbo : &wrapper, color);
        const RenderViewport viewport(outputRect, scale, target, QPoint());
        const Region logicalOverlay(viewport.mapFromDeviceCoordinatesAligned(overlay));
        const Region logicalTriangle(viewport.mapFromDeviceCoordinatesAligned(triangle));
        GLFramebuffer::pushFramebuffer(&fbo);
        const auto pop = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
        glViewport(0, 0, size.width(), size.height());
        glClearBufferfv(GL_COLOR, 0, dark);
        GPURenderer renderer;
        QVERIFY(renderer.initialize());
        QVERIFY(renderer.prepareTargets(target, viewport));

        for (int frame = 0; frame < frameCount; ++frame) {
            const Rect currentHighlight = (frame == 0 || frame == 4) ? highlightA
                : (frame == 1 || frame == 5 || frame == 6 || frame == 7) ? highlightB : Rect();
            const bool skip = frame == 2;
            const bool reuse = frame == 5;
            Region damage(overlay);
            damage += unrelatedHighlight;
            if (frame == 8) {
                // Prefilter taps span this one-pixel gap in otherwise full damage.
                damage = Region(Rect(QPoint(), scene)).subtracted(Rect(0, 0, 1, 1));
            }
            for (const Rect &rect : damage.rects()) {
                clearRect(rotation.map(rect, scene), size.height(), dark);
            }
            if (!currentHighlight.isEmpty()) {
                clearRect(rotation.map(currentHighlight, scene), size.height(), highlight);
            }
            if (frame % 2) {
                clearRect(rotation.map(unrelatedHighlight, scene), size.height(), highlight);
            }

            if (!skip) {
                const int pose = reuse ? 4 : frame;
                const Rect source = frame == 7 ? Rect() : Rect(overlay.x() + pose * 9 + 11, overlay.y() + 24, 18, 15);
                const Region logicalSource = source.isEmpty() ? Region() : Region(viewport.mapFromDeviceCoordinatesAligned(source));
                // The reference fills the entire Bloom pyramid and imports the full
                // background, using the same damage mask for final compositing.
                QVERIFY(renderer.beginFrame(target, viewport, logicalOverlay,
                                            incremental ? logicalSource : fullOutput,
                                            logicalTriangle, &damage, reuse));
                if (!reuse) {
                    const auto imported = QRegularExpression(QStringLiteral("import_px=([0-9]+)"))
                                              .match(renderer.diagnosticStatus());
                    QVERIFY(imported.hasMatch());
                    const auto pixels = imported.captured(1).toLongLong();
                    if (incremental) {
                        QVERIFY(pixels > 0 && pixels < outputPixels / 10);
                        largestLocalImport = std::max(largestLocalImport, pixels);
                    } else {
                        QCOMPARE(pixels, outputPixels);
                    }
                }
                if (!source.isEmpty()) {
                    clearRect(source, scene.height(), particle);
                }
                QVERIFY(renderer.updateBloom(target));
                clearRect(triangle, scene.height(), postBloom);
                renderer.endFrame(target, viewport, logicalOverlay, true);
            }
            std::vector<float> pixels(std::size_t(size.width()) * size.height() * 4);
            glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_FLOAT, pixels.data());
            if (!incremental) {
                reference[frame] = std::move(pixels);
            } else {
                float maxError = 0.0f;
                for (std::size_t i = 0; i < pixels.size(); ++i) {
                    maxError = std::max(maxError, std::abs(pixels[i] - reference[frame][i]));
                }
                maxPixelError = std::max(maxPixelError, maxError);
                QVERIFY2(maxError <= .002f, qPrintable(QStringLiteral("frame=%1 maxError=%2").arg(frame).arg(maxError)));
            }
        }
        if (incremental) {
            const auto status = renderer.diagnosticStatus();
            QVERIFY(status.contains(QStringLiteral(":bloom_local=7:bloom_reuse=1")));
        }
    }
    qInfo() << "Max RGB/A difference:" << maxPixelError
            << "Largest local import:" << largestLocalImport << "of" << outputPixels << "pixels";
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::transparentParticleLayerBlendsAndReuses_data()
{
    QTest::addColumn<int>("transfer");
    QTest::addColumn<double>("peak");
    QTest::addColumn<double>("reference");
    QTest::newRow("linear") << int(TransferFunction::linear) << 80.0 << 80.0;
    QTest::newRow("sRGB") << int(TransferFunction::sRGB) << 80.0 << 80.0;
    QTest::newRow("HDR compositor") << int(TransferFunction::gamma22) << 900.0 << 500.0;
    QTest::newRow("PQ") << int(TransferFunction::PerceptualQuantizer) << 10000.0 << 500.0;
}

void GpuTests::transparentParticleLayerBlendsAndReuses()
{
    QFETCH(int, transfer);
    QFETCH(double, peak);
    QFETCH(double, reference);
    const QSize size(192, 144);
    const Region output(Rect(QPoint(), size));
    const Region particles(24, 32, 12, 16);
    const Region damage(0, 0, 96, 96);
    const auto &primaries = peak > reference ? Colorimetry::BT2020 : Colorimetry::BT709;
    const TransferFunction tf(TransferFunction::Type(transfer), 0, peak);
    const auto color = std::make_shared<ColorDescription>(primaries, tf, reference, 0, reference, peak);
    auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
    QVERIFY(texture);
    GLFramebuffer fbo(texture.get());
    QVERIFY(fbo.valid());
    GLFramebuffer wrapper(fbo.handle(), size);
    // This target has no sampleable texture. Transparent mode must still avoid a blit.
    const RenderTarget target(&wrapper, color);
    const RenderTarget sampleable(&fbo, color);
    const RenderViewport viewport(RectF(0, 0, size.width(), size.height()), 1, target, {});
    GLFramebuffer::pushFramebuffer(&fbo);
    const auto pop = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
    glViewport(0, 0, size.width(), size.height());
    GPURenderer renderer;
    QVERIFY(renderer.initialize());
    QVERIFY(renderer.prepareTargets(target, viewport));

    const GLfloat desktop[]{.25f, .375f, .5f, .75f};
    const GLfloat changedDesktop[]{.5f, .375f, .25f, .625f};
    const GLfloat foreground[]{.4f, .2f, .1f, .25f};
    const auto toOutput = Colorimetry::BT709.relativeColorimetricTo(primaries);
    const float black = tf.whiteNitsToEncoded(0);
    const float referenceWhite = tf.whiteNitsToEncoded(reference);
    const auto assertPixel = [](const std::array<float, 4> &actual, const GLfloat *expected) {
        for (int i = 0; i < 4; ++i) {
            QVERIFY(std::abs(actual[i] - expected[i]) < .002f);
        }
    };
    glClearBufferfv(GL_COLOR, 0, desktop);
    QVERIFY(renderer.beginFrame(target, viewport, output, particles, {}, &damage, false, true));
    QVERIFY(renderer.diagnosticStatus().contains(QStringLiteral("import_mode=none")));
    QVERIFY(renderer.diagnosticStatus().contains(QStringLiteral(":bg=0x0:")));
    QVERIFY(renderer.diagnosticStatus().contains(QStringLiteral(":import_px=0:")));
    glEnable(GL_SCISSOR_TEST);
    glScissor(24, size.height() - 48, 12, 16);
    glClearBufferfv(GL_COLOR, 0, foreground);
    glDisable(GL_SCISSOR_TEST);
    renderer.endFrame(target, viewport, output, renderer.updateBloom(target));
    assertPixel(readPixel(90, size.height() - 90), desktop);
    const auto first = readPixel(28, size.height() - 40);
    const auto encodedForeground = tf.nitsToEncoded(toOutput.map(QVector3D(.4f, .2f, .1f)) * float(reference));
    const TransferFunction gameSdr(TransferFunction::sRGB, 0, 1);
    const double luminance = .4 * .2126 + .2 * .7152 + .1 * .0722;
    const float backgroundWeight = 1.0f - gameSdr.whiteNitsToEncoded(luminance);
    const GLfloat expected[]{
        encodedForeground.x() + (desktop[0] - black) * backgroundWeight,
        encodedForeground.y() + (desktop[1] - black) * backgroundWeight,
        encodedForeground.z() + (desktop[2] - black) * backgroundWeight,
        desktop[3],
    };
    assertPixel(first, expected);

    glClearBufferfv(GL_COLOR, 0, changedDesktop);
    QVERIFY(renderer.beginFrame(target, viewport, output, particles, {}, &damage, true, true));
    QVERIFY(renderer.reusesParticleLayer());
    renderer.endFrame(target, viewport, output, renderer.updateBloom(target));
    const auto second = readPixel(28, size.height() - 40);
    QVERIFY(std::abs(second[0] - first[0] - (.5f - .25f) * backgroundWeight) < .002f);
    QVERIFY(std::abs(second[3] - changedDesktop[3]) < .002f);

    glClearBufferfv(GL_COLOR, 0, desktop);
    QVERIFY(renderer.beginFrame(target, viewport, output, {}, {}, &damage, false, true));
    renderer.endFrame(target, viewport, output, renderer.updateBloom(target));
    assertPixel(readPixel(28, size.height() - 40), desktop);

    // A saturated highlight from an additive trail has zero material alpha.
    // It must retain the same game SDR color over both black and reference white.
    const GLfloat highlight[]{.08f, .25f, 2.5f, 0.f};
    const auto encodedHighlight = tf.nitsToEncoded(toOutput.map(QVector3D(.08f, .25f, 1.0f)) * float(reference));
    const float highlightBackground = tf.whiteNitsToEncoded(std::min(peak, reference * 1.5));
    for (const float backdrop : {black, referenceWhite, highlightBackground}) {
        const GLfloat neutral[]{backdrop, backdrop, backdrop, .75f};
        glClearBufferfv(GL_COLOR, 0, neutral);
        QVERIFY(renderer.beginFrame(sampleable, viewport, output, {}, particles, &damage,
                                    false, true));
        const bool bloomOk = renderer.updateBloom(sampleable);
        QVERIFY(bloomOk);
        glEnable(GL_SCISSOR_TEST);
        glScissor(24, size.height() - 48, 12, 16);
        glClearBufferfv(GL_COLOR, 0, highlight);
        glDisable(GL_SCISSOR_TEST);
        renderer.endFrame(sampleable, viewport, output, bloomOk);
        const GLfloat expectedHighlight[]{encodedHighlight.x(), encodedHighlight.y(), encodedHighlight.z(), .75f};
        assertPixel(readPixel(28, size.height() - 40), expectedHighlight);
        assertPixel(readPixel(90, size.height() - 90), neutral);
    }

    if (transfer == TransferFunction::sRGB) {
        // A blue halo must fade into a near-white backdrop. Keep the same
        // Bloom cache so we can recover its light from the black-background sample.
        constexpr float pale = .92f;
        const GLfloat dark[]{0, 0, 0, 1};
        const GLfloat neutral[]{pale, pale, pale, 1};
        const GLfloat blue[]{0, 0, 2.5f, 0};
        glClearBufferfv(GL_COLOR, 0, dark);
        QVERIFY(renderer.beginFrame(sampleable, viewport, output, particles, {}, nullptr, false, true));
        glEnable(GL_SCISSOR_TEST);
        glScissor(24, size.height() - 48, 12, 16);
        glClearBufferfv(GL_COLOR, 0, blue);
        glDisable(GL_SCISSOR_TEST);
        renderer.endFrame(sampleable, viewport, output, renderer.updateBloom(sampleable));
        const auto darkHalo = readPixel(22, size.height() - 40);
        QVERIFY(darkHalo[2] > .05f);
        const float haloCoverage = gameSdr.whiteNitsToEncoded(gameSdr.whiteEncodedToNits(darkHalo[2]) * .0722);
        glClearBufferfv(GL_COLOR, 0, neutral);
        QVERIFY(renderer.beginFrame(sampleable, viewport, output, particles, {}, nullptr, true, true));
        QVERIFY(renderer.reusesParticleLayer());
        renderer.endFrame(sampleable, viewport, output, renderer.updateBloom(sampleable));
        const auto halo = readPixel(22, size.height() - 40);
        QVERIFY(std::abs(halo[0] - pale * (1.0f - haloCoverage)) < .003f);
        QVERIFY(halo[2] > pale);
    }

    glClearBufferfv(GL_COLOR, 0, desktop);
    QVERIFY(renderer.beginFrame(sampleable, viewport, output, {}, {}, &damage, true));
    QVERIFY(!renderer.reusesParticleLayer());
    renderer.endFrame(sampleable, viewport, output, renderer.updateBloom(sampleable));
    QVERIFY(renderer.diagnosticStatus().contains(QStringLiteral("import_mode=blit")));
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::linearBlendingUsesGameSdr_data()
{
    QTest::addColumn<int>("transfer");
    QTest::addColumn<int>("transform");
    QTest::addColumn<double>("scale");
    QTest::addColumn<bool>("sampleable");
    QTest::newRow("SDR") << int(TransferFunction::sRGB) << int(OutputTransform::Normal) << 1.0 << true;
    QTest::newRow("HDR") << int(TransferFunction::gamma22) << int(OutputTransform::Normal) << 1.0 << true;
    QTest::newRow("PQ-fractional") << int(TransferFunction::PerceptualQuantizer) << int(OutputTransform::Normal) << 1.6 << false;
    QTest::newRow("HDR-rotated") << int(TransferFunction::gamma22) << int(OutputTransform::Rotate90) << 1.25 << true;
    QTest::newRow("HDR-flipped") << int(TransferFunction::gamma22) << int(OutputTransform::FlipX) << 1.25 << true;
}

void GpuTests::linearBlendingUsesGameSdr()
{
    QFETCH(int, transfer);
    QFETCH(int, transform);
    QFETCH(double, scale);
    QFETCH(bool, sampleable);
    const bool hdr = transfer != TransferFunction::sRGB;
    const auto &primaries = hdr ? Colorimetry::BT2020 : Colorimetry::BT709;
    const double reference = hdr ? 500 : 80;
    const double peak = transfer == TransferFunction::PerceptualQuantizer ? 10000 : hdr ? 900 : 80;
    const TransferFunction tf(TransferFunction::Type(transfer), 0, peak);
    const auto cd = std::make_shared<ColorDescription>(primaries, tf, reference, 0, reference, peak);
    const QSize size(192, 144);
    const OutputTransform rotation{OutputTransform::Kind(transform)};
    auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
    QVERIFY(texture);
    texture->setContentTransform(rotation);
    GLFramebuffer fbo(texture.get());
    QVERIFY(fbo.valid());
    GLFramebuffer wrapper(fbo.handle(), size);
    const RenderTarget target(sampleable ? &fbo : &wrapper, cd);
    const QSize sceneSize = target.transformedSize();
    const RectF outputRect(QPointF(-23, 37), QSizeF(sceneSize) / scale);
    const Region output(outputRect.roundedOut());
    const RenderViewport viewport(outputRect, scale, target, QPoint());
    const Rect particlePixels(38, 46, 16, 16);
    const Region particleRegion(viewport.mapFromDeviceCoordinatesAligned(particlePixels));
    const Rect targetPixels = rotation.map(particlePixels, sceneSize);
    const auto clearArea = [](const Rect &rect, int height, const GLfloat *rgba) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(rect.x(), height - rect.bottom(), rect.width(), rect.height());
        glClearBufferfv(GL_COLOR, 0, rgba);
        glDisable(GL_SCISSOR_TEST);
    };
    GLFramebuffer::pushFramebuffer(&fbo);
    const auto pop = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
    glViewport(0, 0, size.width(), size.height());
    GPURenderer renderer;
    QVERIFY(renderer.initialize());
    QVERIFY(renderer.prepareTargets(target, viewport));

    const float unaffectedHighlight = tf.whiteNitsToEncoded(reference * (hdr ? 1.5 : .6));
    const GLfloat untouched[]{unaffectedHighlight, unaffectedHighlight, unaffectedHighlight, .875f};
    const QVector3D emission(.12f, .09f, 1.3f);
    const GLfloat particle[]{emission.x(), emission.y(), emission.z(), .25f};
    const auto toDisplay = Colorimetry::BT709.relativeColorimetricTo(primaries);
    const auto toGame = primaries.relativeColorimetricTo(Colorimetry::BT709);
    const auto clipSdr = [](const QVector3D &rgb) {
        return QVector3D(std::clamp(rgb.x(), 0.f, 1.f), std::clamp(rgb.y(), 0.f, 1.f),
                         std::clamp(rgb.z(), 0.f, 1.f));
    };
    const std::array backgrounds{QVector3D(), QVector3D(.72f, .76f, .81f),
        hdr ? QVector3D(1.6f, 1.45f, 1.3f) : QVector3D(.18f, .36f, .52f)};
    for (std::size_t i = 0; i < backgrounds.size(); ++i) {
        const bool reuse = i != 0;
        glClearBufferfv(GL_COLOR, 0, untouched);
        const Region damage = reuse ? Region(particlePixels) : Region(Rect(QPoint(), sceneSize));
        const QVector3D desktop = tf.nitsToEncoded(toDisplay.map(backgrounds[i]) * float(reference));
        const GLfloat backdrop[]{desktop.x(), desktop.y(), desktop.z(), .625f};
        clearArea(targetPixels, size.height(), backdrop);

        QVERIFY(renderer.beginFrame(target, viewport, output, {}, particleRegion, &damage, reuse));
        QCOMPARE(renderer.reusesParticleLayer(), reuse);
        if (!reuse) {
            clearArea(particlePixels, sceneSize.height(), particle);
        }
        renderer.updateBloom(target);
        renderer.endFrame(target, viewport, output, false);
        QVERIFY(renderer.diagnosticStatus().contains(QStringLiteral("import_mode=blit")));

        const auto actual = readPixel(targetPixels.x() + 8, size.height() - targetPixels.y() - 8);
        const QVector3D linearDesktop = tf.encodedToNits(desktop) / float(reference);
        const QVector3D gameDesktop = clipSdr(toGame.map(linearDesktop));
        const QVector3D result = toDisplay.map(clipSdr(gameDesktop * .75f + emission))
            + (linearDesktop - toDisplay.map(gameDesktop)) * .75f;
        const auto expected = tf.nitsToEncoded(result * float(reference));
        for (int channel = 0; channel < 3; ++channel) {
            QVERIFY2(std::abs(actual[channel] - expected[channel]) < .002f,
                     qPrintable(QStringLiteral("channel %1: actual %2 expected %3")
                         .arg(channel).arg(actual[channel]).arg(expected[channel])));
        }
        QCOMPARE(actual[3], .625f);
        const float brightest = std::max({actual[0], actual[1], actual[2]});
        if (hdr && i == 2) {
            QVERIFY(tf.whiteEncodedToNits(brightest) > reference * 1.1);
        } else {
            QVERIFY(tf.whiteEncodedToNits(brightest) <= reference * 1.001);
        }
        const auto outside = readPixel(5, 5);
        for (int channel = 0; channel < 4; ++channel) {
            QVERIFY(std::abs(outside[channel] - untouched[channel]) < .001f);
        }
    }
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::outputColorMatchesGameWorkingSpace_data()
{
    QTest::addColumn<int>("gamut");
    QTest::addColumn<int>("transfer");
    QTest::addColumn<double>("peak");
    QTest::newRow("709-gamma22") << 0 << int(TransferFunction::gamma22) << 80.0;
    QTest::newRow("P3-gamma22") << 1 << int(TransferFunction::gamma22) << 80.0;
    QTest::newRow("2020-gamma22") << 2 << int(TransferFunction::gamma22) << 80.0;
    QTest::newRow("2020-PQ") << 2 << int(TransferFunction::PerceptualQuantizer) << 10000.0;
    QTest::newRow("2020-HLG-1000") << 2 << int(TransferFunction::HLG) << 1000.0;
    QTest::newRow("2020-HLG-600") << 2 << int(TransferFunction::HLG) << 600.0;
    QTest::newRow("709-sRGB") << 0 << int(TransferFunction::sRGB) << 80.0;
    QTest::newRow("709-linear") << 0 << int(TransferFunction::linear) << 80.0;
    QTest::newRow("709-BT1886") << 0 << int(TransferFunction::BT1886) << 80.0;
}

void GpuTests::outputColorMatchesGameWorkingSpace()
{
    QFETCH(int, gamut);
    QFETCH(int, transfer);
    QFETCH(double, peak);
    const auto &primaries = gamut == 1 ? Colorimetry::DisplayP3
        : gamut == 2 ? Colorimetry::BT2020 : Colorimetry::BT709;
    const bool hlg = transfer == TransferFunction::HLG;
    const TransferFunction tf(TransferFunction::Type(transfer), hlg ? .05 : 0, peak);
    const auto cd = std::make_shared<ColorDescription>(primaries, tf, 80, 0, 80, tf.maxLuminance);
    const QSize size(32, 32);
    auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
    GLFramebuffer fbo(texture.get());
    QVERIFY(fbo.valid());
    RenderTarget target(&fbo, cd);
    RenderViewport viewport(RectF(0, 0, 32, 32), 1, target, QPoint());
    GLFramebuffer::pushFramebuffer(&fbo);
    const auto popFramebuffer = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
    const QVector3D background = tf.nitsToEncoded(QVector3D(40, .1f, 2));
    const GLfloat clear[]{background.x(), background.y(), background.z(), 1};
    glClearBufferfv(GL_COLOR, 0, clear);
    const auto before = readPixel(1, 1);
    {
        GPURenderer renderer;
        QVERIFY(renderer.initialize());
        QVERIFY(renderer.prepareTargets(target, viewport));
        const Region output(0, 0, 32, 32);
        QVERIFY(renderer.beginFrame(target, viewport, output, Region(8, 8, 16, 16)));
        QCOMPARE(readPixel(1, 1), (std::array<float, 4>{}));
        glEnable(GL_SCISSOR_TEST);
        glScissor(8, 8, 16, 16);
        // Source color is in the original game's linear BT.709 working space.
        // Keep it below the Bloom threshold to isolate final color conversion.
        const GLfloat source[]{.125f, .25f, .5f, 1};
        glClearBufferfv(GL_COLOR, 0, source);
        glDisable(GL_SCISSOR_TEST);
        renderer.endFrame(target, viewport, output, renderer.updateBloom(target));
    }
    const auto actual = readPixel(16, 16);
    const auto outside = readPixel(1, 1);
    const auto linear = Colorimetry::BT709.relativeColorimetricTo(primaries)
        .map(QVector3D(.125f, .25f, .5f));
    const auto expected = tf.nitsToEncoded(linear * 80);
    for (int ch = 0; ch < 3; ++ch) {
        QVERIFY2(std::abs(actual[ch] - expected[ch]) < .002f,
            qPrintable(QStringLiteral("channel=%1 actual=%2 expected=%3")
                .arg(ch).arg(actual[ch]).arg(expected[ch])));
        QVERIFY(std::abs(outside[ch] - before[ch]) < .002f);
    }
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::patternedBackgroundRoundTrips_data()
{
    QTest::addColumn<int>("transform");
    QTest::addColumn<double>("scale");
    QTest::addColumn<bool>("direct");
    for (int transform = 0; transform < 8; ++transform) {
        for (double scale : {1.0, 1.25, 1.5, 1.6}) {
            const QByteArray name = QByteArray::number(transform) + '-' + QByteArray::number(scale);
            QTest::newRow(name.constData()) << transform << scale << true;
        }
    }
    QTest::newRow("blit") << 0 << 1.0 << false;
    QTest::newRow("blit-125") << 0 << 1.25 << false;
    QTest::newRow("blit-150") << 0 << 1.5 << false;
    QTest::newRow("blit-fractional") << 0 << 1.6 << false;
}

void GpuTests::patternedBackgroundRoundTrips()
{
    QFETCH(int, transform);
    QFETCH(double, scale);
    QFETCH(bool, direct);
    const QSize size(129, 97);
    auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
    texture->setContentTransform(OutputTransform(OutputTransform::Kind(transform)));
    texture->setFilter(GL_LINEAR);
    std::vector<float> pattern(std::size_t(size.width()) * size.height() * 4);
    for (int y = 0; y < size.height(); ++y) {
        for (int x = 0; x < size.width(); ++x) {
            const std::size_t i = std::size_t(y * size.width() + x) * 4;
            pattern[i] = .02f + .2f * x / size.width();
            pattern[i+1] = .03f + .15f * y / size.height();
            pattern[i+2] = (x/11 + y/7) % 2 ? .08f : .18f;
            pattern[i+3] = 1;
        }
    }
    texture->bind();
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, size.width(), size.height(), GL_RGBA, GL_FLOAT, pattern.data());
    GLFramebuffer fbo(texture.get());
    QVERIFY(fbo.valid());
    GLFramebuffer wrapper(fbo.handle(), size);
    const auto cd = std::make_shared<ColorDescription>(Colorimetry::BT709,
        TransferFunction(TransferFunction::gamma22, 0, 80), 80, 0, 80, 80);
    RenderTarget target(direct ? &fbo : &wrapper, cd);
    const QSize transformedSize = target.transformedSize();
    RenderViewport viewport(RectF(-211, 37, transformedSize.width()/scale, transformedSize.height()/scale),
        scale, target, QPoint());
    GLFramebuffer::pushFramebuffer(&fbo);
    const auto popFramebuffer = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
    std::vector<float> before(pattern.size()), after(pattern.size());
    glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_FLOAT, before.data());
    {
        GPURenderer renderer;
        QVERIFY(renderer.initialize());
        QVERIFY(renderer.prepareTargets(target, viewport));
        const Region dirty(-202, 44, 37, 29);
        QVERIFY(renderer.beginFrame(target, viewport, dirty, {}));
        renderer.endFrame(target, viewport, dirty, renderer.updateBloom(target));
    }
    glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_FLOAT, after.data());
    float maxError = 0;
    std::size_t maxIndex = 0;
    for (std::size_t i = 0; i < before.size(); ++i) {
        if (const float error = std::abs(before[i] - after[i]); error > maxError) {
            maxError = error;
            maxIndex = i;
        }
    }
    QVERIFY2(maxError < .0005f, qPrintable(QStringLiteral("maxError=%1 pixel=(%2,%3)")
        .arg(maxError).arg((maxIndex/4)%size.width()).arg((maxIndex/4)/size.width())));
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::overlappingParticlesUseAdditiveBlendEquation()
{
    const QSize size(640, 360);
    auto texture = baclickfx::allocateTexture(GL_RGBA16F, size);
    GLFramebuffer fbo(texture.get());
    QVERIFY(fbo.valid());
    RenderTarget target(&fbo);
    const RenderViewport viewport(RectF(0, 0, size.width(), size.height()), 1.0, target, QPoint());
    const Region output(0, 0, size.width(), size.height());
    GLFramebuffer::pushFramebuffer(&fbo);
    const auto pop = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
    const auto resetBlend = qScopeGuard([] { glBlendEquation(GL_FUNC_ADD); });

    GPURenderer renderer;
    QVERIFY(renderer.initialize());
    QVERIFY(renderer.prepareTargets(target, viewport));
    const auto params = baclickfx::buildSubsystemMap(1, 1, size.height(), size.width());
    baclickfx::Rng rng(42);
    auto first = makeClickInstance(QPointF(316, 180), params, 1, rng);
    auto second = makeClickInstance(QPointF(324, 180), params, 1, rng);
    initializeClickBirth(first, 1.0 / 60);
    initializeClickBirth(second, 1.0 / 60);
    advanceClickInstance(first, .065);
    advanceClickInstance(second, .023);
    TrailStream trail;
    trail.beginStroke(QPointF(285, 180.5));
    trail.addSegment(QPointF(285, 180.5), QPointF(315, 180.5));
    trail.addSegment(QPointF(315, 180.5), QPointF(350, 180.5));
    const auto strokes = buildTrailStrokes(trail, params.trail);
    QVERIFY(!strokes.empty());
    const auto mesh = baclickfx::loadMeshProfiles(BA_CLICK_FX_SOURCE_DIR "/assets/Cylinder002.obj");
    QVERIFY(!mesh.cylinder002.mesh.faces.empty());

    std::array<std::vector<float>, 3> frames;
    std::array<std::vector<float>, 2> composited;
    const GLfloat black[]{0, 0, 0, 1};
    for (std::size_t i = 0; i < frames.size(); ++i) {
        glClearBufferfv(GL_COLOR, 0, black);
        const GLenum hostRgb = i == 2 ? GL_FUNC_REVERSE_SUBTRACT : GL_FUNC_ADD;
        const GLenum hostAlpha = i == 2 ? GL_MAX : GL_FUNC_ADD;
        glBlendEquationSeparate(hostRgb, hostAlpha);
        QVERIFY(renderer.beginFrame(target, viewport, output, output));
        if (i != 1) {
            renderer.renderTrail(strokes, params.trail, {});
        }
        renderer.renderClickBase(first, {});
        renderer.renderClickBase(second, {});
        renderer.renderClickMeshTri(first, mesh.cylinder002, {});
        renderer.renderClickMeshTri(second, mesh.cylinder002, {});
        if (i == 1) {
            renderer.renderTrail(strokes, params.trail, {});
        }
        frames[i].resize(std::size_t(size.width()) * size.height() * 4);
        glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_FLOAT, frames[i].data());
        const bool bloomOk = renderer.updateBloom(target);
        renderer.endFrame(target, viewport, output, bloomOk);
        if (i < composited.size()) {
            composited[i].resize(frames[i].size());
            glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_FLOAT, composited[i].data());
        }
        GLint restoredRgb = 0, restoredAlpha = 0;
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &restoredRgb);
        glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &restoredAlpha);
        QCOMPARE(restoredRgb, GLint(hostRgb));
        QCOMPARE(restoredAlpha, GLint(hostAlpha));
    }

    float orderDifference = 0;
    float outputDifference = 0;
    float hostDifference = 0;
    for (std::size_t i = 0; i < frames[0].size(); ++i) {
        if (i % 4 == 3) {
            continue;
        }
        orderDifference = std::max(orderDifference, std::abs(frames[0][i] - frames[1][i]));
        hostDifference = std::max(hostDifference, std::abs(frames[0][i] - frames[2][i]));
        outputDifference = std::max(outputDifference, std::abs(composited[0][i] - composited[1][i]));
    }
    qInfo() << "Peak RGB delta from moving Trail after Ring, linear and composited:"
            << orderDifference << outputDifference;
    QVERIFY(orderDifference > .01f);
    QVERIFY(outputDifference > 1.f / 255);
    QVERIFY2(hostDifference < .001f, qPrintable(QStringLiteral("Inherited blend equation changed RGB by %1").arg(hostDifference)));
    QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
}

void GpuTests::compositingWithAndWithoutDesktop_data()
{
    QTest::addColumn<int>("bits");
    QTest::addColumn<double>("scale");
    QTest::addColumn<int>("transform");
    QTest::addColumn<bool>("direct");
    QTest::addColumn<bool>("hdr");
    QTest::newRow("rgb8") << 8 << 1.0 << int(OutputTransform::Normal) << true << false;
    QTest::newRow("rgb10") << 10 << 1.0 << int(OutputTransform::Normal) << true << false;
    QTest::newRow("fractional") << 8 << 1.25 << int(OutputTransform::Normal) << true << false;
    QTest::newRow("rotated") << 8 << 1.25 << int(OutputTransform::Rotate90) << true << false;
    QTest::newRow("hdr") << 10 << 1.0 << int(OutputTransform::Normal) << true << true;
    QTest::newRow("blit") << 8 << 1.0 << int(OutputTransform::Normal) << false << false;
}

void GpuTests::compositingWithAndWithoutDesktop()
{
    QFETCH(int, bits);
    QFETCH(double, scale);
    QFETCH(int, transform);
    QFETCH(bool, direct);
    QFETCH(bool, hdr);
    const QSize size(480, 360);
    const GLenum pixelType = bits == 8 ? GL_UNSIGNED_BYTE : GL_UNSIGNED_INT_2_10_10_10_REV;
    auto texture = baclickfx::allocateTexture(bits == 8 ? GL_RGBA8 : GL_RGB10_A2, size);
    QVERIFY(texture);
    texture->setContentTransform(OutputTransform(OutputTransform::Kind(transform)));
    texture->setFilter(GL_LINEAR);
    GLFramebuffer fbo(texture.get());
    QVERIFY(fbo.valid());
    GLFramebuffer wrapper(fbo.handle(), size);
    const double maxNits = hdr ? 160 : 80;
    const auto cd = std::make_shared<ColorDescription>(Colorimetry::BT709,
        TransferFunction(TransferFunction::gamma22, 0, maxNits), 80, 0, maxNits, maxNits);
    const RenderTarget target(direct ? &fbo : &wrapper, cd);
    const QSize transformed = target.transformedSize();
    const RectF output(-80, 32, transformed.width() / scale, transformed.height() / scale);
    const RenderViewport viewport(output, scale, target, QPoint());
    const QPointF origin = output.topLeft();
    const QPointF center = output.center();
    const Region damage(output.rounded());
    const auto params = baclickfx::buildSubsystemMap(1, 1, output.height(), output.width());
    const auto mesh = baclickfx::loadMeshProfiles(BA_CLICK_FX_SOURCE_DIR "/assets/Cylinder002.obj");
    QVERIFY(!mesh.cylinder002.mesh.faces.empty());

    const unsigned maxCode = (1u << bits) - 1;
    std::vector<std::uint32_t> background(size.width() * size.height());
    for (int y = 0; y < size.height(); ++y) {
        for (int x = 0; x < size.width(); ++x) {
            const unsigned r = (x / 7 + y / 11) % 2 ? maxCode / 20 : maxCode / 2;
            const unsigned g = maxCode * x / size.width();
            const unsigned b = maxCode * y / size.height();
            if (bits == 8) {
                auto *pixel = reinterpret_cast<unsigned char *>(&background[y * size.width() + x]);
                pixel[0] = r;
                pixel[1] = g;
                pixel[2] = b;
                pixel[3] = 255;
            } else {
                background[y * size.width() + x] = r | (g << 10) | (b << 20) | (3u << 30);
            }
        }
    }
    const GLboolean dither = glIsEnabled(GL_DITHER);
    glDisable(GL_DITHER);
    const auto restoreDither = qScopeGuard([=] {
        if (dither) {
            glEnable(GL_DITHER);
        }
    });
    GLFramebuffer::pushFramebuffer(target.framebuffer());
    const auto pop = qScopeGuard([] { GLFramebuffer::popFramebuffer(); });
    glViewport(0, 0, size.width(), size.height());
    std::array<std::vector<std::uint32_t>, 3> reference;
    bool backgroundChangedComposite = false;
    for (bool skipBackground : {false, true}) {
        GPURenderer renderer;
        QVERIFY(renderer.initialize());
        QVERIFY(renderer.prepareTargets(target, viewport));
        for (int frame = 0; frame < 3; ++frame) {
            texture->bind();
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, size.width(), size.height(), GL_RGBA, pixelType, background.data());
            const QPointF pos = center + QPointF(frame * 46 - 35, -11);
            baclickfx::Rng rng(42);
            auto ring = makeClickInstance(pos, params, 1, rng);
            auto meshTri = makeClickInstance(pos + QPointF(6, 0), params, 1, rng);
            auto post = makeClickInstance(pos + QPointF(89, 34), params, 1, rng);
            initializeClickBirth(ring, 1.0 / 60);
            initializeClickBirth(meshTri, 1.0 / 60);
            initializeClickBirth(post, 1.0 / 60);
            advanceClickInstance(ring, .065);
            advanceClickInstance(meshTri, .023);
            advanceClickInstance(post, .065);
            const Region source = frame < 2 ? Region(Rect(int(pos.x()) - 70, int(pos.y()) - 62, 146, 128))
                                           : Region();
            const Region postRegion(Rect(int(post.center.x()) - 31, int(post.center.y()) - 31, 62, 62));
            TrailStream trail;
            trail.beginStroke(pos + QPointF(-20, 0));
            trail.addSegment(pos + QPointF(-20, 0), pos + QPointF(20, 1));
            QVERIFY(renderer.beginFrame(target, viewport, damage, source, postRegion, nullptr, false, skipBackground));
            if (frame < 2) {
                // Guarantee a bright halo on both low-precision targets.
                const QPointF local = (pos - origin) * scale;
                const GLfloat highlight[]{6, 3, 2, 0};
                glEnable(GL_SCISSOR_TEST);
                glScissor(int(local.x()) - 8, transformed.height() - int(local.y()) - 8, 16, 16);
                glClearBufferfv(GL_COLOR, 0, highlight);
                glDisable(GL_SCISSOR_TEST);
                renderer.renderTrail(buildTrailStrokes(trail, params.trail), params.trail, origin);
                renderer.renderClickBase(ring, origin);
                renderer.renderClickBase(meshTri, origin);
                renderer.renderClickMeshTri(ring, mesh.cylinder002, origin);
                renderer.renderClickMeshTri(meshTri, mesh.cylinder002, origin);
            }
            const bool bloomOk = renderer.updateBloom(target);
            QVERIFY(bloomOk);
            renderer.renderClickAdditive(post, origin);
            renderer.endFrame(target, viewport, damage, bloomOk);
            const auto status = renderer.diagnosticStatus();
            QVERIFY(status.contains(skipBackground ? QStringLiteral("import_mode=none")
                            : QStringLiteral("import_mode=blit")));
            std::vector<std::uint32_t> actual(background.size());
            glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, pixelType, actual.data());
            QCOMPARE(glGetError(), GLenum(GL_NO_ERROR));
            QVERIFY(actual != background);
            if (!skipBackground) {
                reference[frame] = std::move(actual);
            } else {
                backgroundChangedComposite |= actual != reference[frame];
            }
        }
    }
    QVERIFY(backgroundChangedComposite);
}

QTEST_GUILESS_MAIN(GpuTests)
#include "gpu_tests.moc"
