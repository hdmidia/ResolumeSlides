#include "ResolumeSlidesPlugin.h"
#include "PlatformUtils.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace ffglex;
using namespace rslides;

namespace {

enum ParamID : FFUInt32 {
    PT_OPEN_PANEL = 0,
    PT_PREV_SLIDE,
    PT_NEXT_SLIDE,
    PT_FIRST_SLIDE,
    PT_BLACKOUT,
    PT_TRANSITION,
    PT_TRANSITION_TIME,
    PT_SCALE_MODE,
    PT_FOLDER_PATH,
    PT_GLOBAL_CLICKER
};

constexpr float kMaxTransitionSeconds = 3.0f;

static CFFGLPluginInfo PluginInfo(
    PluginFactory<ResolumeSlidesPlugin>,
    "RSL1",                                              // Unique 4-char FFGL ID
    "Resolume Slides",                                   // Display name in Resolume
    2,                                                   // FFGL API major version
    1,                                                   // FFGL API minor version
    1,                                                   // Plugin major version
    2,                                                   // Plugin minor version
    FF_SOURCE,                                           // Plugin type: Source
    "Cross-platform PPTX, PDF & Image Slide Presenter",  // Description
    "ResolumeSlides - Windows & macOS FFGL 2.1 Source"   // About
);

static const char kVertexShader[] = R"(#version 410 core
layout(location = 0) in vec4 vPosition;
layout(location = 1) in vec2 vUV;

out vec2 vTexCoord;

void main()
{
    gl_Position = vPosition;
    vTexCoord = vUV;
}
)";

static const char kFragmentShader[] = R"(#version 410 core
uniform sampler2D uTexCurr;
uniform sampler2D uTexPrev;
uniform int uHasCurr;
uniform int uHasPrev;
uniform float uAspectOut;
uniform float uAspectCurr;
uniform float uAspectPrev;
uniform int uScaleMode;
uniform int uTransType;
uniform float uTransProgress;
uniform float uVisibility;

in vec2 vTexCoord;
out vec4 fragColor;

vec4 sampleSlide(sampler2D tex, int hasTex, float texAspect, vec2 uv)
{
    if (hasTex == 0) {
        return vec4(0.0, 0.0, 0.0, 0.0);
    }

    vec2 mapped = uv;
    if (uScaleMode == 0) {
        // Fit (Letterbox / Pillarbox)
        if (uAspectOut > texAspect) {
            float scale = uAspectOut / max(texAspect, 0.0001);
            mapped.x = (uv.x - 0.5) * scale + 0.5;
        } else {
            float scale = texAspect / max(uAspectOut, 0.0001);
            mapped.y = (uv.y - 0.5) * scale + 0.5;
        }
    } else if (uScaleMode == 1) {
        // Fill (Crop)
        if (uAspectOut > texAspect) {
            float scale = texAspect / max(uAspectOut, 0.0001);
            mapped.y = (uv.y - 0.5) * scale + 0.5;
        } else {
            float scale = uAspectOut / max(texAspect, 0.0001);
            mapped.x = (uv.x - 0.5) * scale + 0.5;
        }
    }
    // uScaleMode == 2 -> Stretch (direct UV)

    if (mapped.x < 0.0 || mapped.x > 1.0 || mapped.y < 0.0 || mapped.y > 1.0) {
        return vec4(0.0, 0.0, 0.0, 0.0);
    }
    return texture(tex, mapped);
}

void main()
{
    float t = clamp(uTransProgress, 0.0, 1.0);
    float ease = t * t * (3.0 - 2.0 * t);

    vec4 col = vec4(0.0);

    if (uTransType == 0 || t >= 0.9999 || uHasPrev == 0) {
        // Cut or transition finished
        col = sampleSlide(uTexCurr, uHasCurr, uAspectCurr, vTexCoord);
    } else if (uTransType == 1) {
        // Crossfade
        vec4 cPrev = sampleSlide(uTexPrev, uHasPrev, uAspectPrev, vTexCoord);
        vec4 cCurr = sampleSlide(uTexCurr, uHasCurr, uAspectCurr, vTexCoord);
        col = mix(cPrev, cCurr, ease);
    } else if (uTransType == 2) {
        // Slide Left (new enters from right)
        vec2 uvPrev = vTexCoord + vec2(ease, 0.0);
        vec2 uvCurr = vTexCoord - vec2(1.0 - ease, 0.0);
        vec4 cPrev = (uvPrev.x >= 0.0 && uvPrev.x <= 1.0)
            ? sampleSlide(uTexPrev, uHasPrev, uAspectPrev, uvPrev)
            : vec4(0.0);
        vec4 cCurr = (uvCurr.x >= 0.0 && uvCurr.x <= 1.0)
            ? sampleSlide(uTexCurr, uHasCurr, uAspectCurr, uvCurr)
            : vec4(0.0);
        col = cPrev + cCurr;
    } else if (uTransType == 3) {
        // Slide Right (new enters from left)
        vec2 uvPrev = vTexCoord - vec2(ease, 0.0);
        vec2 uvCurr = vTexCoord + vec2(1.0 - ease, 0.0);
        vec4 cPrev = (uvPrev.x >= 0.0 && uvPrev.x <= 1.0)
            ? sampleSlide(uTexPrev, uHasPrev, uAspectPrev, uvPrev)
            : vec4(0.0);
        vec4 cCurr = (uvCurr.x >= 0.0 && uvCurr.x <= 1.0)
            ? sampleSlide(uTexCurr, uHasCurr, uAspectCurr, uvCurr)
            : vec4(0.0);
        col = cPrev + cCurr;
    } else if (uTransType == 4) {
        // Zoom Fade
        float prevScale = 1.0 - 0.08 * ease;
        float currScale = 1.08 - 0.08 * ease;
        vec2 uvPrev = (vTexCoord - 0.5) * prevScale + 0.5;
        vec2 uvCurr = (vTexCoord - 0.5) * currScale + 0.5;
        vec4 cPrev = sampleSlide(uTexPrev, uHasPrev, uAspectPrev, uvPrev);
        vec4 cCurr = sampleSlide(uTexCurr, uHasCurr, uAspectCurr, uvCurr);
        col = mix(cPrev, cCurr, ease);
    } else if (uTransType == 5) {
        // Dip to Black
        if (t < 0.5) {
            float k = 1.0 - smoothstep(0.0, 0.5, t);
            vec4 cPrev = sampleSlide(uTexPrev, uHasPrev, uAspectPrev, vTexCoord);
            col = vec4(cPrev.rgb * k, cPrev.a * k);
        } else {
            float k = smoothstep(0.5, 1.0, t);
            vec4 cCurr = sampleSlide(uTexCurr, uHasCurr, uAspectCurr, vTexCoord);
            col = vec4(cCurr.rgb * k, cCurr.a * k);
        }
    } else if (uTransType == 6) {
        // Push Up (new enters from bottom, old leaves through top)
        vec2 uvPrev = vTexCoord - vec2(0.0, ease);
        vec2 uvCurr = vTexCoord + vec2(0.0, 1.0 - ease);
        vec4 cPrev = (uvPrev.y >= 0.0 && uvPrev.y <= 1.0)
            ? sampleSlide(uTexPrev, uHasPrev, uAspectPrev, uvPrev)
            : vec4(0.0);
        vec4 cCurr = (uvCurr.y >= 0.0 && uvCurr.y <= 1.0)
            ? sampleSlide(uTexCurr, uHasCurr, uAspectCurr, uvCurr)
            : vec4(0.0);
        col = cPrev + cCurr;
    } else {
        // Push Down (new enters from top, old leaves through bottom)
        vec2 uvPrev = vTexCoord + vec2(0.0, ease);
        vec2 uvCurr = vTexCoord - vec2(0.0, 1.0 - ease);
        vec4 cPrev = (uvPrev.y >= 0.0 && uvPrev.y <= 1.0)
            ? sampleSlide(uTexPrev, uHasPrev, uAspectPrev, uvPrev)
            : vec4(0.0);
        vec4 cCurr = (uvCurr.y >= 0.0 && uvCurr.y <= 1.0)
            ? sampleSlide(uTexCurr, uHasCurr, uAspectCurr, uvCurr)
            : vec4(0.0);
        col = cPrev + cCurr;
    }

    float vis = clamp(uVisibility, 0.0, 1.0);
    fragColor = vec4(col.rgb * vis, col.a * vis);
}
)";

GLuint createEmptyTexture() {
    GLuint id = 0;
    glGenTextures(1, &id);
    if (id != 0) {
        Scoped2DTextureBinding bind(id);
        const uint8_t zero[4] = {0, 0, 0, 0};
        GLint prevAlign = 4;
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &prevAlign);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero);
        glPixelStorei(GL_UNPACK_ALIGNMENT, prevAlign);
    }
    return id;
}

} // namespace

ResolumeSlidesPlugin::ResolumeSlidesPlugin()
    : deck_(std::make_shared<SlideDeck>()),
      globalClicker_(std::make_shared<GlobalClicker>(deck_)) {
    SetMinInputs(0);
    SetMaxInputs(0);

    SetParamInfof(PT_OPEN_PANEL, "Open Panel", FF_TYPE_EVENT);
    SetParamInfof(PT_PREV_SLIDE, "Prev Slide", FF_TYPE_EVENT);
    SetParamInfof(PT_NEXT_SLIDE, "Next Slide", FF_TYPE_EVENT);
    SetParamInfof(PT_FIRST_SLIDE, "First Slide", FF_TYPE_EVENT);
    SetParamInfof(PT_BLACKOUT, "Blackout", FF_TYPE_BOOLEAN);

    SetOptionParamInfo(PT_TRANSITION, "Transition", 8, 1.0f);
    SetParamElementInfo(PT_TRANSITION, 0, "Cut", 0.0f);
    SetParamElementInfo(PT_TRANSITION, 1, "Crossfade", 1.0f);
    SetParamElementInfo(PT_TRANSITION, 2, "Slide Left", 2.0f);
    SetParamElementInfo(PT_TRANSITION, 3, "Slide Right", 3.0f);
    SetParamElementInfo(PT_TRANSITION, 4, "Zoom Fade", 4.0f);
    SetParamElementInfo(PT_TRANSITION, 5, "Dip to Black", 5.0f);
    SetParamElementInfo(PT_TRANSITION, 6, "Push Up", 6.0f);
    SetParamElementInfo(PT_TRANSITION, 7, "Push Down", 7.0f);

    SetParamInfof(PT_TRANSITION_TIME, "Transition Time", FF_TYPE_STANDARD);

    SetOptionParamInfo(PT_SCALE_MODE, "Scale Mode", 3, 0.0f);
    SetParamElementInfo(PT_SCALE_MODE, 0, "Fit (Letterbox)", 0.0f);
    SetParamElementInfo(PT_SCALE_MODE, 1, "Fill (Crop)", 1.0f);
    SetParamElementInfo(PT_SCALE_MODE, 2, "Stretch", 2.0f);

    SetParamInfo(PT_FOLDER_PATH, "Folder Path", FF_TYPE_TEXT, "");
    SetParamInfof(PT_GLOBAL_CLICKER, "Global Clicker", FF_TYPE_BOOLEAN);
}

ResolumeSlidesPlugin::~ResolumeSlidesPlugin() {
    if (globalClicker_) {
        globalClicker_->setEnabled(false);
    }
    if (httpServer_) {
        httpServer_->stop();
        httpServer_.reset();
    }
}

FFResult ResolumeSlidesPlugin::InitGL(const FFGLViewportStruct* vp) {
    if (!shader_.Compile(kVertexShader, kFragmentShader)) {
        FFGLLog::LogToHost("ResolumeSlides: failed to compile OpenGL 4.1 shader");
        DeInitGL();
        return FF_FAIL;
    }

    if (!quad_.Initialise()) {
        FFGLLog::LogToHost("ResolumeSlides: failed to initialize screen quad");
        DeInitGL();
        return FF_FAIL;
    }

    {
        ScopedShaderBinding shaderBinding(shader_.GetGLID());
        locTexCurr_ = shader_.FindUniform("uTexCurr");
        locTexPrev_ = shader_.FindUniform("uTexPrev");
        locHasCurr_ = shader_.FindUniform("uHasCurr");
        locHasPrev_ = shader_.FindUniform("uHasPrev");
        locAspectOut_ = shader_.FindUniform("uAspectOut");
        locAspectCurr_ = shader_.FindUniform("uAspectCurr");
        locAspectPrev_ = shader_.FindUniform("uAspectPrev");
        locScaleMode_ = shader_.FindUniform("uScaleMode");
        locTransType_ = shader_.FindUniform("uTransType");
        locTransProgress_ = shader_.FindUniform("uTransProgress");
        locVisibility_ = shader_.FindUniform("uVisibility");
    }

    glGenTextures(1, &texCurr_);
    glGenTextures(1, &texPrev_);
    texEmpty_ = createEmptyTexture();

    // Enable automatic disk persistence & restore last session for live instances (never prototype)
    deck_->enablePersistence(true);
    if (deck_->loadSessionFromDisk()) {
        FFGLLog::LogToHost("ResolumeSlides: Restored previous presentation session from local cache");
    }

    uploadedCurrId_ = 0;
    uploadedPrevId_ = 0;
    hasPrevClock_ = false;
    visibility_ = deck_->getBlackout() ? 0.0f : 1.0f;

    isGLInitialized_ = true;

    // Start the embedded web control panel server only for live GL instances (not prototype).
    httpServer_ = std::make_unique<HttpServer>(deck_, globalClicker_);
    const int boundPort = httpServer_->start(9876, 9920);
    deck_->setServerPort(boundPort);
    if (boundPort > 0) {
        std::string msg = "ResolumeSlides: Control panel listening at http://127.0.0.1:" + std::to_string(boundPort);
        FFGLLog::LogToHost(msg.c_str());
    } else {
        FFGLLog::LogToHost("ResolumeSlides: Warning - could not bind local HTTP server port (9876-9920)");
    }

    if (globalClickerRequested_ && globalClicker_) {
        globalClicker_->setEnabled(true);
    }

    return CFFGLPlugin::InitGL(vp);
}

void ResolumeSlidesPlugin::uploadSlideTexture(GLuint texId,
                                              const std::shared_ptr<const SlideItem>& slide,
                                              uint64_t& uploadedId,
                                              float& aspectOut) {
    if (!slide || slide->rgba.empty() || slide->width <= 0 || slide->height <= 0) {
        uploadedId = 0;
        return;
    }

    aspectOut = static_cast<float>(slide->width) / static_cast<float>(slide->height);
    if (uploadedId == slide->id) {
        return;
    }

    Scoped2DTextureBinding bind(texId);
    GLint prevAlign = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &prevAlign);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D,
                 0,
                 GL_RGBA8,
                 slide->width,
                 slide->height,
                 0,
                 GL_RGBA,
                 GL_UNSIGNED_BYTE,
                 slide->rgba.data());

    glPixelStorei(GL_UNPACK_ALIGNMENT, prevAlign);
    uploadedId = slide->id;
}

FFResult ResolumeSlidesPlugin::ProcessOpenGL(ProcessOpenGLStruct* /*pGL*/) {
    const auto now = std::chrono::steady_clock::now();
    float dt = 0.016f;
    if (hasPrevClock_) {
        dt = std::chrono::duration<float>(now - lastFrameTime_).count();
        dt = std::max(0.0f, std::min(dt, 0.1f));
    }
    lastFrameTime_ = now;
    hasPrevClock_ = true;

    const RenderFrameState state = deck_->getRenderFrameState();

    if (state.transitionSequence != lastTransitionSeq_) {
        lastTransitionSeq_ = state.transitionSequence;
        transElapsed_ = 0.0f;
    } else {
        transElapsed_ += dt;
    }

    uploadSlideTexture(texCurr_, state.currentSlide, uploadedCurrId_, aspectCurr_);
    uploadSlideTexture(texPrev_, state.previousSlide, uploadedPrevId_, aspectPrev_);

    const float targetVis = state.blackout ? 0.0f : 1.0f;
    const float blackoutSpeed = (state.transitionType == TransitionType::Cut) ? 100.0f : (1.0f / 0.30f);
    if (visibility_ < targetVis) {
        visibility_ = std::min(targetVis, visibility_ + dt * blackoutSpeed);
    } else if (visibility_ > targetVis) {
        visibility_ = std::max(targetVis, visibility_ - dt * blackoutSpeed);
    }

    float progress = 1.0f;
    if (state.transitionType != TransitionType::Cut && state.transitionDuration > 0.001f) {
        progress = std::max(0.0f, std::min(1.0f, transElapsed_ / state.transitionDuration));
    }

    const float outW = static_cast<float>(std::max<FFUInt32>(1u, currentViewport.width));
    const float outH = static_cast<float>(std::max<FFUInt32>(1u, currentViewport.height));
    const float aspectOut = outW / outH;

    ScopedShaderBinding shaderBinding(shader_.GetGLID());

    ScopedSamplerActivation act0(0);
    Scoped2DTextureBinding bind0(uploadedCurrId_ != 0 ? texCurr_ : texEmpty_);
    ScopedSamplerActivation act1(1);
    Scoped2DTextureBinding bind1(uploadedPrevId_ != 0 ? texPrev_ : texEmpty_);

    glUniform1i(locTexCurr_, 0);
    glUniform1i(locTexPrev_, 1);
    glUniform1i(locHasCurr_, uploadedCurrId_ != 0 ? 1 : 0);
    glUniform1i(locHasPrev_, uploadedPrevId_ != 0 ? 1 : 0);
    glUniform1f(locAspectOut_, aspectOut);
    glUniform1f(locAspectCurr_, aspectCurr_);
    glUniform1f(locAspectPrev_, aspectPrev_);
    glUniform1i(locScaleMode_, static_cast<int>(state.scaleMode));
    glUniform1i(locTransType_, static_cast<int>(state.transitionType));
    glUniform1f(locTransProgress_, progress);
    glUniform1f(locVisibility_, visibility_);

    quad_.Draw();

    return FF_SUCCESS;
}

void ResolumeSlidesPlugin::freeTextures() {
    if (texCurr_ != 0) {
        glDeleteTextures(1, &texCurr_);
        texCurr_ = 0;
    }
    if (texPrev_ != 0) {
        glDeleteTextures(1, &texPrev_);
        texPrev_ = 0;
    }
    if (texEmpty_ != 0) {
        glDeleteTextures(1, &texEmpty_);
        texEmpty_ = 0;
    }
    uploadedCurrId_ = 0;
    uploadedPrevId_ = 0;
}

FFResult ResolumeSlidesPlugin::DeInitGL() {
    isGLInitialized_ = false;
    deck_->saveSessionToDisk();
    deck_->enablePersistence(false);
    if (globalClicker_) {
        globalClicker_->setEnabled(false);
    }
    if (httpServer_) {
        httpServer_->stop();
        httpServer_.reset();
    }
    deck_->setServerPort(0);

    freeTextures();
    shader_.FreeGLResources();
    quad_.Release();

    locTexCurr_ = -1;
    locTexPrev_ = -1;
    locHasCurr_ = -1;
    locHasPrev_ = -1;
    locAspectOut_ = -1;
    locAspectCurr_ = -1;
    locAspectPrev_ = -1;
    locScaleMode_ = -1;
    locTransType_ = -1;
    locTransProgress_ = -1;
    locVisibility_ = -1;

    return FF_SUCCESS;
}

FFResult ResolumeSlidesPlugin::SetFloatParameter(unsigned int index, float value) {
    switch (index) {
    case PT_OPEN_PANEL: {
        const bool pressed = (value >= 0.5f);
        if (pressed && !openPanelPressed_) {
            const int port = deck_->getServerPort();
            if (port > 0) {
                openUrlInBrowser("http://127.0.0.1:" + std::to_string(port) + "/");
            }
        }
        openPanelPressed_ = pressed;
        return FF_SUCCESS;
    }
    case PT_PREV_SLIDE: {
        const bool pressed = (value >= 0.5f);
        if (pressed && !prevEventPressed_) {
            deck_->prevSlide();
        }
        prevEventPressed_ = pressed;
        return FF_SUCCESS;
    }
    case PT_NEXT_SLIDE: {
        const bool pressed = (value >= 0.5f);
        if (pressed && !nextEventPressed_) {
            deck_->nextSlide();
        }
        nextEventPressed_ = pressed;
        return FF_SUCCESS;
    }
    case PT_FIRST_SLIDE: {
        const bool pressed = (value >= 0.5f);
        if (pressed && !firstEventPressed_) {
            deck_->firstSlide();
        }
        firstEventPressed_ = pressed;
        return FF_SUCCESS;
    }
    case PT_BLACKOUT:
        deck_->setBlackout(value >= 0.5f);
        return FF_SUCCESS;
    case PT_TRANSITION: {
        const int idx = std::max(0, std::min(7, static_cast<int>(std::lround(value))));
        deck_->setTransitionType(static_cast<TransitionType>(idx));
        return FF_SUCCESS;
    }
    case PT_TRANSITION_TIME: {
        const float clamped = std::max(0.0f, std::min(1.0f, value));
        deck_->setTransitionDuration(clamped * kMaxTransitionSeconds);
        return FF_SUCCESS;
    }
    case PT_SCALE_MODE: {
        const int idx = std::max(0, std::min(2, static_cast<int>(std::lround(value))));
        deck_->setScaleMode(static_cast<ScaleMode>(idx));
        return FF_SUCCESS;
    }
    case PT_GLOBAL_CLICKER: {
        const bool enable = (value >= 0.5f);
        globalClickerRequested_ = enable;
        if (isGLInitialized_ && globalClicker_) {
            globalClicker_->setEnabled(enable);
        }
        return FF_SUCCESS;
    }
    default:
        return FF_FAIL;
    }
}

float ResolumeSlidesPlugin::GetFloatParameter(unsigned int index) {
    switch (index) {
    case PT_OPEN_PANEL:
        return openPanelPressed_ ? 1.0f : 0.0f;
    case PT_PREV_SLIDE:
        return prevEventPressed_ ? 1.0f : 0.0f;
    case PT_NEXT_SLIDE:
        return nextEventPressed_ ? 1.0f : 0.0f;
    case PT_FIRST_SLIDE:
        return firstEventPressed_ ? 1.0f : 0.0f;
    case PT_BLACKOUT:
        return deck_->getBlackout() ? 1.0f : 0.0f;
    case PT_TRANSITION:
        return static_cast<float>(static_cast<int>(deck_->getTransitionType()));
    case PT_TRANSITION_TIME:
        return std::max(0.0f, std::min(1.0f, deck_->getTransitionDuration() / kMaxTransitionSeconds));
    case PT_SCALE_MODE:
        return static_cast<float>(static_cast<int>(deck_->getScaleMode()));
    case PT_GLOBAL_CLICKER:
        if (isGLInitialized_ && globalClicker_) {
            return globalClicker_->isEnabled() ? 1.0f : 0.0f;
        }
        return globalClickerRequested_ ? 1.0f : 0.0f;
    default:
        return 0.0f;
    }
}

FFResult ResolumeSlidesPlugin::SetTextParameter(unsigned int index, const char* value) {
    if (index == PT_FOLDER_PATH) {
        const std::string newPath = value ? std::string(value) : std::string();
        if (newPath != folderPathParam_) {
            folderPathParam_ = newPath;
            if (!folderPathParam_.empty()) {
                std::string err;
                const int loaded = deck_->loadFromPath(folderPathParam_, &err);
                if (loaded < 0 && !err.empty()) {
                    FFGLLog::LogToHost(("ResolumeSlides: " + err).c_str());
                }
            }
        }
        return FF_SUCCESS;
    }
    return FF_FAIL;
}

char* ResolumeSlidesPlugin::GetTextParameter(unsigned int index) {
    static thread_local char buffer[1024];
    if (index == PT_FOLDER_PATH) {
        std::strncpy(buffer, folderPathParam_.c_str(), sizeof(buffer) - 1);
        buffer[sizeof(buffer) - 1] = '\0';
        return buffer;
    }
    buffer[0] = '\0';
    return buffer;
}

char* ResolumeSlidesPlugin::GetParameterDisplay(unsigned int index) {
    static thread_local char display[64];
    if (index == PT_TRANSITION_TIME) {
        std::snprintf(display, sizeof(display), "%.2f s", deck_->getTransitionDuration());
        return display;
    }
    return CFFGLPlugin::GetParameterDisplay(index);
}
