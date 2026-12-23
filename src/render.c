/* Presentation: VAAPI surfaces are imported as DMABUFs into GLES textures, with
 * no copy and without going through Vulkan. */
#include <stdio.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_drm.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
#include "nl.h"

static SDL_Window *window;
static SDL_GLContext gl;
static EGLDisplay egl;
static PFNEGLCREATEIMAGEKHRPROC createImage;
static PFNEGLDESTROYIMAGEKHRPROC destroyImage;
static PFNGLEGLIMAGETARGETTEXTURE2DOESPROC imageTexture;

static GLuint videoProgram, overlayProgram, planes[3], overlayTexture, emptyVao;
static GLint uMatrix, uOffset, uScale, uPlanes, uPq, uChromaShift, uRect, uOverlayRect;
static EGLImageKHR images[2];
static AVFrame *shown, *mapped;
static struct SwsContext *sws;
static AVFrame *converted;
static int videoW, videoH, overlayW, overlayH;
static bool overlayCentered, haveVideo;

static const char vertexSource[] =
    "#version 300 es\n"
    "uniform vec4 rect; out vec2 uv;\n"
    "void main(){ vec2 p=vec2(gl_VertexID&1,gl_VertexID>>1); uv=p;"
    " gl_Position=vec4(rect.x+p.x*rect.z, rect.y-p.y*rect.w,0,1); }";
static const char videoSource[] =
    "#version 300 es\n"
    "precision highp float; in vec2 uv; out vec4 color;\n"
    "uniform sampler2D p0,p1,p2; uniform mat3 matrix; uniform vec3 offset;\n"
    "uniform float scale,chromaShift; uniform int planes; uniform bool pq;\n"
    "vec3 eotf(vec3 e){ vec3 p=pow(max(e,0.),vec3(1./78.84375));\n"
    " return 10000.*pow(max(p-.8359375,0.)/(18.8515625-18.6875*p),vec3(1./.1593017578125)); }\n"
    "void main(){ vec2 c=uv+vec2(chromaShift,0.);\n"
    " vec3 yuv=vec3(texture(p0,uv).r, planes==2 ? texture(p1,c).rg : vec2(texture(p1,c).r,texture(p2,c).r));\n"
    " vec3 rgb=matrix*(yuv*scale-offset);\n"
    " if(pq){\n" /* HDR10 on an SDR screen: 203 nits = white, soft shoulder to 1000 nits */
    "  vec3 l=eotf(clamp(rgb,0.,1.))/203.;\n"
    "  l=mat3(1.6605,-.1246,-.0182,-.5876,1.1329,-.1006,-.0728,-.0083,1.1187)*l; l=max(l,0.);\n"
    "  float m=max(max(l.r,l.g),max(l.b,1e-6)), w=4.926, k=.75;\n"
    "  float t=m<=k?m:k+(1.-k)*(1.-exp(-(m-k)/(1.-k)))/(1.-exp(-(w-k)/(1.-k)));\n"
    "  l=min(l*(t/m),1.);\n"
    "  rgb=mix(12.92*l,1.055*pow(l,vec3(1./2.4))-.055,step(.0031308,l));\n"
    " }\n color=vec4(rgb,1.); }";
static const char overlaySource[] =
    "#version 300 es\n"
    "precision mediump float; in vec2 uv; out vec4 color; uniform sampler2D p0;\n"
    "void main(){ color=texture(p0,uv).bgra; }";

static GLuint Shader(GLenum type, const char *source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    GLint ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(shader, sizeof(log), NULL, log);
        fprintf(stderr, "shader: %s\n", log);
    }
    return shader;
}
static GLuint Program(const char *fragment) {
    GLuint program = glCreateProgram();
    glAttachShader(program, Shader(GL_VERTEX_SHADER, vertexSource));
    glAttachShader(program, Shader(GL_FRAGMENT_SHADER, fragment));
    glLinkProgram(program);
    glUseProgram(program);
    static const char *const names[] = {"p0", "p1", "p2"};
    for (int i = 0; i < 3; i++) glUniform1i(glGetUniformLocation(program, names[i]), i);
    return program;
}
static void Texture(GLuint *texture, GLint filter) {
    glGenTextures(1, texture);
    glBindTexture(GL_TEXTURE_2D, *texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

bool RenderInit(SDL_Window *w) {
    window = w;
    gl = SDL_GL_CreateContext(window);
    if (!gl) { fprintf(stderr, "OpenGL ES: %s\n", SDL_GetError()); return false; }
    egl = SDL_EGL_GetCurrentDisplay();
    createImage = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    destroyImage = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
    imageTexture = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    /* On Wayland ShowNewest() paces the frames; the driver would queue one more. */
    const char *driver = SDL_GetCurrentVideoDriver();
    SDL_GL_SetSwapInterval(cfg.vsync && driver && strcmp(driver, "wayland") ? 1 : 0);
    videoProgram = Program(videoSource);
    uMatrix = glGetUniformLocation(videoProgram, "matrix");
    uOffset = glGetUniformLocation(videoProgram, "offset");
    uScale = glGetUniformLocation(videoProgram, "scale");
    uPlanes = glGetUniformLocation(videoProgram, "planes");
    uPq = glGetUniformLocation(videoProgram, "pq");
    uChromaShift = glGetUniformLocation(videoProgram, "chromaShift");
    uRect = glGetUniformLocation(videoProgram, "rect");
    overlayProgram = Program(overlaySource);
    uOverlayRect = glGetUniformLocation(overlayProgram, "rect");
    for (int i = 0; i < 3; i++) Texture(&planes[i], GL_LINEAR);
    Texture(&overlayTexture, GL_NEAREST);
    glGenVertexArrays(1, &emptyVao);
    glBindVertexArray(emptyVao);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    return glGetError() == GL_NO_ERROR;
}

static void ReleaseFrame(void) {
    for (int i = 0; i < 2; i++) {
        if (images[i]) destroyImage(egl, images[i]);
        images[i] = NULL;
    }
    av_frame_free(&mapped);
    av_frame_free(&shown);
}

static bool ImportDmabuf(AVFrame *frame) {
    if (!createImage || !destroyImage || !imageTexture) return false;
    mapped = av_frame_alloc();
    mapped->format = AV_PIX_FMT_DRM_PRIME;
    int err = av_hwframe_map(mapped, frame, AV_HWFRAME_MAP_READ | AV_HWFRAME_MAP_DIRECT);
    if (err < 0) { fprintf(stderr, "render: DMABUF export failed: %s\n", av_err2str(err)); return false; }
    const AVDRMFrameDescriptor *d = (const AVDRMFrameDescriptor *)mapped->data[0];
    if (d->nb_layers != 2) { fprintf(stderr, "render: unexpected layer count %d\n", d->nb_layers); return false; }
    for (int i = 0; i < 2; i++) {
        const AVDRMPlaneDescriptor *p = &d->layers[i].planes[0];
        const AVDRMObjectDescriptor *o = &d->objects[p->object_index];
        EGLint attributes[] = {
            EGL_WIDTH, i ? (frame->width + 1) / 2 : frame->width,
            EGL_HEIGHT, i ? (frame->height + 1) / 2 : frame->height,
            EGL_LINUX_DRM_FOURCC_EXT, (EGLint)d->layers[i].format,
            EGL_DMA_BUF_PLANE0_FD_EXT, o->fd,
            EGL_DMA_BUF_PLANE0_OFFSET_EXT, (EGLint)p->offset,
            EGL_DMA_BUF_PLANE0_PITCH_EXT, (EGLint)p->pitch,
            EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, (EGLint)(o->format_modifier & 0xffffffff),
            EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, (EGLint)(o->format_modifier >> 32),
            EGL_NONE};
        if (o->format_modifier == ((1ULL << 56) - 1)) attributes[12] = EGL_NONE; /* no modifier known */
        images[i] = createImage(egl, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, attributes);
        if (!images[i]) { fprintf(stderr, "render: EGL import failed (0x%x)\n", eglGetError()); return false; }
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, planes[i]);
        imageTexture(GL_TEXTURE_2D, images[i]);
    }
    return glGetError() == GL_NO_ERROR;
}

static bool Upload(const AVFrame *frame) {
    const AVFrame *source = frame;
    if (frame->format != AV_PIX_FMT_YUV420P && frame->format != AV_PIX_FMT_YUVJ420P) {
        /* Layout and depth only: keep the samples' range, the shader handles it. */
        if (!converted || converted->width != frame->width || converted->height != frame->height) {
            av_frame_free(&converted);
            converted = av_frame_alloc();
            converted->format = AV_PIX_FMT_YUV420P;
            converted->width = frame->width;
            converted->height = frame->height;
            if (av_frame_get_buffer(converted, 0) < 0) return false;
        }
        sws = sws_getCachedContext(sws, frame->width, frame->height, frame->format, frame->width, frame->height,
                                   AV_PIX_FMT_YUV420P, SWS_POINT, NULL, NULL, NULL);
        if (!sws) return false;
        sws_scale(sws, (const uint8_t *const *)frame->data, frame->linesize, 0, frame->height,
                  converted->data, converted->linesize);
        source = converted;
    }
    for (int i = 0; i < 3; i++) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, planes[i]);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, source->linesize[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, i ? (frame->width + 1) / 2 : frame->width,
                     i ? (frame->height + 1) / 2 : frame->height, 0, GL_RED, GL_UNSIGNED_BYTE, source->data[i]);
    }
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    return glGetError() == GL_NO_ERROR;
}

static void Colors(const AVFrame *frame, IHS_StreamColorspace cs, bool deep) {
    bool full, hdr = false;
    float kr = 0.2126f, kb = 0.0722f;
    if (cs == IHS_StreamColorspaceUnknown) { /* the host did not say: trust the bitstream */
        full = frame->color_range == AVCOL_RANGE_JPEG;
        if (frame->colorspace == AVCOL_SPC_BT470BG || frame->colorspace == AVCOL_SPC_SMPTE170M) kr = 0.299f, kb = 0.114f;
        if (frame->colorspace == AVCOL_SPC_BT2020_NCL) kr = 0.2627f, kb = 0.0593f;
        hdr = frame->color_trc == AVCOL_TRC_SMPTE2084;
    } else {
        full = cs == IHS_StreamColorspaceBT601Full || cs == IHS_StreamColorspaceBT709Full;
        if (cs == IHS_StreamColorspaceBT601 || cs == IHS_StreamColorspaceBT601Full) kr = 0.299f, kb = 0.114f;
        if (cs == IHS_StreamColorspaceHDR10) { kr = 0.2627f; kb = 0.0593f; hdr = true; }
    }
    float kg = 1 - kr - kb, max = deep ? 1023.f : 255.f, unit = deep ? 4.f : 1.f;
    float y = full ? 1 : max / (219 * unit), c = full ? 1 : max / (224 * unit);
    float matrix[9] = {y, y, y,
                       0, -c * 2 * (1 - kb) * kb / kg, c * 2 * (1 - kb),
                       c * 2 * (1 - kr), -c * 2 * (1 - kr) * kr / kg, 0};
    glUniformMatrix3fv(uMatrix, 1, GL_FALSE, matrix);
    glUniform3f(uOffset, full ? 0 : 16 * unit / max, 128 * unit / max, 128 * unit / max);
    glUniform1f(uScale, deep ? 65535.f / (64 * 1023) : 1.f); /* P010 keeps its 10 bits on top */
    glUniform1i(uPq, hdr);
}

bool RenderVideo(AVFrame *frame, IHS_StreamColorspace colorspace) {
    ReleaseFrame();
    shown = frame;
    glUseProgram(videoProgram);
    bool ok, deep = false;
    if (frame->format == AV_PIX_FMT_VAAPI) {
        deep = ((AVHWFramesContext *)frame->hw_frames_ctx->data)->sw_format == AV_PIX_FMT_P010;
        ok = ImportDmabuf(frame);
        glUniform1i(uPlanes, 2);
    } else {
        ok = Upload(frame);
        glUniform1i(uPlanes, 3);
    }
    if (!ok) { ReleaseFrame(); haveVideo = false; return false; }
    Colors(frame, colorspace, deep);
    glUniform1f(uChromaShift, 0.5f / (float)frame->width); /* chroma is left-sited */
    videoW = frame->width;
    videoH = frame->height;
    haveVideo = true;
    return true;
}
bool RenderHasVideo(void) { return haveVideo; }

/* Letterboxed video rectangle inside a w x h area. */
static SDL_FRect Fit(float w, float h) {
    if (!videoW || !videoH) return (SDL_FRect){0, 0, w, h};
    float scale = SDL_min(w / (float)videoW, h / (float)videoH);
    float vw = (float)videoW * scale, vh = (float)videoH * scale;
    return (SDL_FRect){SDL_floorf((w - vw) / 2), SDL_floorf((h - vh) / 2), vw, vh};
}
SDL_FRect RenderVideoRect(void) {
    int w, h;
    SDL_GetWindowSize(window, &w, &h);
    return Fit((float)w, (float)h);
}

void RenderOverlay(const char *text, bool centered) {
    overlayW = 0;
    if (!text || !text[0]) return;
    int columns = 0, rows = 1, column = 0;
    for (const char *c = text; *c; c++) {
        if (*c == '\n') { rows++; column = 0; } else columns = SDL_max(columns, ++column);
    }
    int w = columns * 8 + 16, h = rows * 12 + 12;
    SDL_Surface *surface = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_ARGB8888);
    SDL_Renderer *renderer = surface ? SDL_CreateSoftwareRenderer(surface) : NULL;
    if (renderer) {
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 190);
        SDL_RenderClear(renderer);
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        char line[256];
        int y = 8;
        for (const char *c = text; *c; y += 12) {
            size_t n = strcspn(c, "\n");
            SDL_strlcpy(line, c, SDL_min(n + 1, sizeof(line)));
            SDL_RenderDebugText(renderer, 8, (float)y, line);
            c += n + (c[n] == '\n');
        }
        SDL_RenderPresent(renderer);
        SDL_DestroyRenderer(renderer);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, overlayTexture);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, surface->pitch / 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, surface->pixels);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        overlayW = w;
        overlayH = h;
        overlayCentered = centered;
    }
    SDL_DestroySurface(surface);
}

static void Quad(GLint uniform, SDL_FRect r, float w, float h) {
    glUniform4f(uniform, r.x / w * 2 - 1, 1 - r.y / h * 2, r.w / w * 2, r.h / h * 2);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}
static void Draw(int pw, int ph) {
    float w = (float)pw, h = (float)ph;
    glViewport(0, 0, pw, ph);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (haveVideo) {
        glUseProgram(videoProgram);
        for (int i = 0; i < 3; i++) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, planes[i]);
        }
        Quad(uRect, Fit(w, h), w, h);
    }
    if (overlayW) {
        /* Whole-number zoom keeps the bitmap font sharp. */
        float zoom = SDL_floorf(overlayCentered ? SDL_min(w * .8f / (float)overlayW, h * .8f / (float)overlayH) : h / 540);
        zoom = SDL_clamp(zoom, 1.f, 6.f);
        SDL_FRect r = {8, 8, (float)overlayW * zoom, (float)overlayH * zoom};
        if (overlayCentered) { r.x = SDL_floorf((w - r.w) / 2); r.y = SDL_floorf((h - r.h) / 2); }
        glUseProgram(overlayProgram);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, overlayTexture);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        Quad(uOverlayRect, r, w, h);
        glDisable(GL_BLEND);
    }
}
void RenderPresent(void) {
    int w, h;
    SDL_GetWindowSizeInPixels(window, &w, &h);
    Draw(w, h);
    SDL_GL_SwapWindow(window);
}

/* Test aid: draws offscreen at w x h and writes a PPM. */
bool RenderSave(const char *path, int w, int h) {
    GLuint buffer, target;
    glGenFramebuffers(1, &buffer);
    glActiveTexture(GL_TEXTURE3);
    Texture(&target, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glBindFramebuffer(GL_FRAMEBUFFER, buffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    Draw(w, h);
    uint8_t *pixels = SDL_malloc((size_t)w * h * 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    FILE *file = fopen(path, "wb");
    if (file) {
        fprintf(file, "P6 %d %d 255\n", w, h);
        for (int y = h - 1; y >= 0; y--)
            for (int x = 0; x < w; x++) fwrite(pixels + ((size_t)y * w + x) * 4, 3, 1, file);
        fclose(file);
    }
    SDL_free(pixels);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &buffer);
    glDeleteTextures(1, &target);
    return file && glGetError() == GL_NO_ERROR;
}

void RenderQuit(void) {
    if (!gl) return;
    ReleaseFrame();
    av_frame_free(&converted);
    sws_freeContext(sws);
    SDL_GL_DestroyContext(gl);
    gl = NULL;
}
