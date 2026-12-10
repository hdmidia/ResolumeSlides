#pragma once

#include <FFGLSDK.h>

#include "GlobalClicker.h"
#include "HttpServer.h"
#include "SlideDeck.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

class ResolumeSlidesPlugin : public CFFGLPlugin {
public:
    ResolumeSlidesPlugin();
    ~ResolumeSlidesPlugin() override;

    FFResult InitGL(const FFGLViewportStruct* vp) override;
    FFResult ProcessOpenGL(ProcessOpenGLStruct* pGL) override;
    FFResult DeInitGL() override;

    FFResult SetFloatParameter(unsigned int index, float value) override;
    float GetFloatParameter(unsigned int index) override;

    FFResult SetTextParameter(unsigned int index, const char* value) override;
    char* GetTextParameter(unsigned int index) override;
    char* GetParameterDisplay(unsigned int index) override;

private:
    void uploadSlideTexture(GLuint texId,
                            const std::shared_ptr<const rslides::SlideItem>& slide,
                            uint64_t& uploadedId,
                            float& aspectOut);
    void freeTextures();

    std::shared_ptr<rslides::SlideDeck> deck_;
    std::shared_ptr<rslides::GlobalClicker> globalClicker_;
    std::unique_ptr<rslides::HttpServer> httpServer_;

    std::string folderPathParam_;
    bool isGLInitialized_ = false;
    bool globalClickerRequested_ = false;
    bool prevEventPressed_ = false;
    bool nextEventPressed_ = false;
    bool firstEventPressed_ = false;
    bool openPanelPressed_ = false;

    ffglex::FFGLShader shader_;
    ffglex::FFGLScreenQuad quad_;

    GLuint texCurr_ = 0;
    GLuint texPrev_ = 0;
    GLuint texEmpty_ = 0;

    uint64_t uploadedCurrId_ = 0;
    uint64_t uploadedPrevId_ = 0;
    float aspectCurr_ = 16.0f / 9.0f;
    float aspectPrev_ = 16.0f / 9.0f;

    uint64_t lastTransitionSeq_ = 0;
    float transElapsed_ = 10.0f;
    float visibility_ = 1.0f;
    bool hasPrevClock_ = false;
    std::chrono::steady_clock::time_point lastFrameTime_;

    GLint locTexCurr_ = -1;
    GLint locTexPrev_ = -1;
    GLint locHasCurr_ = -1;
    GLint locHasPrev_ = -1;
    GLint locAspectOut_ = -1;
    GLint locAspectCurr_ = -1;
    GLint locAspectPrev_ = -1;
    GLint locScaleMode_ = -1;
    GLint locTransType_ = -1;
    GLint locTransProgress_ = -1;
    GLint locVisibility_ = -1;
};
