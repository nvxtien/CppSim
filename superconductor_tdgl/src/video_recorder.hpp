#pragma once
// ============================================================================
// Reusable Offscreen 1080p 60fps OpenGL3 -> FFmpeg MP4 Recorder
//   Works headless/hidden via an exact WxH GL_RGBA8 FBO, piped directly to
//   /opt/homebrew/bin/ffmpeg (libx264, CRF 18, yuv420p).
// ============================================================================

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER 0x8D40
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif

struct RecordConfig {
    bool        enabled  = false;
    std::string out_path;
    float       duration = 10.0f;
    int         width    = 1920;
    int         height   = 1080;
    int         fps      = 60;
    int         scene    = 1;     // optional scene/mode selector
    float       t_switch = -1.0f; // optional scripted transition time
    float       t_switch2 = -1.0f;
};

static inline RecordConfig parse_record_args(int argc, char** argv) {
    RecordConfig cfg;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--record") == 0 && i + 1 < argc) {
            cfg.enabled = true;
            cfg.out_path = argv[++i];
        } else if (std::strcmp(argv[i], "--duration") == 0 && i + 1 < argc) {
            cfg.duration = std::strtof(argv[++i], nullptr);
        } else if (std::strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
            cfg.width = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
            cfg.height = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
            cfg.fps = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--scene") == 0 && i + 1 < argc) {
            cfg.scene = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--t1") == 0 && i + 1 < argc) {
            cfg.t_switch = std::strtof(argv[++i], nullptr);
        } else if (std::strcmp(argv[i], "--t2") == 0 && i + 1 < argc) {
            cfg.t_switch2 = std::strtof(argv[++i], nullptr);
        }
    }
    return cfg;
}

class OffscreenRecorder {
    using PFN_GenFB    = void (*)(GLsizei, GLuint*);
    using PFN_BindFB   = void (*)(GLenum, GLuint);
    using PFN_FBTex2D  = void (*)(GLenum, GLenum, GLenum, GLuint, GLint);
    using PFN_CheckFB  = GLenum (*)(GLenum);
    using PFN_DelFB    = void (*)(GLsizei, const GLuint*);

    PFN_GenFB   fn_gen_fb_   = nullptr;
    PFN_BindFB  fn_bind_fb_  = nullptr;
    PFN_FBTex2D fn_fb_tex2d_ = nullptr;
    PFN_CheckFB fn_check_fb_ = nullptr;
    PFN_DelFB   fn_del_fb_   = nullptr;

public:
    bool init(const RecordConfig& cfg) {
        w_ = cfg.width;
        h_ = cfg.height;
        fps_ = cfg.fps;
        buf_.resize((size_t)w_ * (size_t)h_ * 4u);

        fn_gen_fb_   = reinterpret_cast<PFN_GenFB>(SDL_GL_GetProcAddress("glGenFramebuffers"));
        fn_bind_fb_  = reinterpret_cast<PFN_BindFB>(SDL_GL_GetProcAddress("glBindFramebuffer"));
        fn_fb_tex2d_ = reinterpret_cast<PFN_FBTex2D>(SDL_GL_GetProcAddress("glFramebufferTexture2D"));
        fn_check_fb_ = reinterpret_cast<PFN_CheckFB>(SDL_GL_GetProcAddress("glCheckFramebufferStatus"));
        fn_del_fb_   = reinterpret_cast<PFN_DelFB>(SDL_GL_GetProcAddress("glDeleteFramebuffers"));
        if (!fn_gen_fb_ || !fn_bind_fb_ || !fn_fb_tex2d_ || !fn_check_fb_ || !fn_del_fb_) {
            std::fprintf(stderr, "OffscreenRecorder: OpenGL FBO functions unavailable!\n");
            return false;
        }

        fn_gen_fb_(1, &fbo_);
        fn_bind_fb_(GL_FRAMEBUFFER, fbo_);

        glGenTextures(1, &tex_);
        glBindTexture(GL_TEXTURE_2D, tex_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w_, h_, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        fn_fb_tex2d_(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_, 0);

        if (fn_check_fb_(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            std::fprintf(stderr, "OffscreenRecorder: FBO incomplete!\n");
            return false;
        }
        fn_bind_fb_(GL_FRAMEBUFFER, 0);

        char cmd[1024];
        std::snprintf(
            cmd, sizeof(cmd),
            "/opt/homebrew/bin/ffmpeg -y -loglevel error "
            "-f rawvideo -pix_fmt rgba -s %dx%d -r %d -i - "
            "-vf vflip -c:v libx264 -preset fast -crf 18 -pix_fmt yuv420p \"%s\"",
            w_, h_, fps_, cfg.out_path.c_str());

        pipe_ = popen(cmd, "w");
        if (!pipe_) {
            std::fprintf(stderr, "OffscreenRecorder: popen ffmpeg failed!\n");
            return false;
        }
        return true;
    }

    void bind() const {
        fn_bind_fb_(GL_FRAMEBUFFER, fbo_);
        glViewport(0, 0, w_, h_);
    }

    void capture_frame() {
        fn_bind_fb_(GL_FRAMEBUFFER, fbo_);
        glReadPixels(0, 0, w_, h_, GL_RGBA, GL_UNSIGNED_BYTE, buf_.data());
        if (pipe_) {
            std::fwrite(buf_.data(), 1, buf_.size(), pipe_);
        }
        fn_bind_fb_(GL_FRAMEBUFFER, 0);
        ++frames_;
    }

    void finish() {
        if (pipe_) {
            pclose(pipe_);
            pipe_ = nullptr;
        }
        if (tex_) { glDeleteTextures(1, &tex_); tex_ = 0; }
        if (fbo_ && fn_del_fb_) { fn_del_fb_(1, &fbo_); fbo_ = 0; }
    }

    ~OffscreenRecorder() { finish(); }

    int width()  const { return w_; }
    int height() const { return h_; }
    int frames() const { return frames_; }

private:
    int w_ = 1920, h_ = 1080, fps_ = 60, frames_ = 0;
    GLuint fbo_ = 0, tex_ = 0;
    FILE* pipe_ = nullptr;
    std::vector<unsigned char> buf_;
};
