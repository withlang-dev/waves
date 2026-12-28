// SDL and OpenGL bridge for the With engine on Apple Silicon.
#define GL_SILENCE_DEPRECATION
#include <SDL.h>
#include <OpenGL/gl3.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <webp/decode.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>

static _Noreturn void fail(const char *format, ...) {
    va_list args;
    va_start(args, format);
    fprintf(stderr, "waves: ");
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
    va_end(args);
    exit(1);
}

static void check_gl(const char *operation) {
    GLenum error = glGetError();
    if (error) fail("OpenGL error 0x%x during %s", error, operation);
}

static unsigned char *read_file(const char *path, size_t *length) {
    FILE *file = fopen(path, "rb");
    if (!file) fail("cannot open %s (run from the project directory)", path);
    if (fseek(file, 0, SEEK_END)) fail("cannot seek %s", path);
    long bytes = ftell(file);
    if (bytes <= 0 || bytes > 64 * 1024 * 1024) fail("invalid length for %s", path);
    if (fseek(file, 0, SEEK_SET)) fail("cannot rewind %s", path);
    unsigned char *data = malloc((size_t)bytes + 1);
    if (!data || fread(data, 1, bytes, file) != (size_t)bytes) fail("cannot read %s", path);
    fclose(file);
    data[bytes] = 0;
    if (length) *length = bytes;
    return data;
}

static void setup_sampler(GLenum target) {
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

// WebGPU's copyExternalImageToTexture into R8 takes red from decoded RGB.
// Preserve row order. The first row is at the bottom of the wave's Z domain.
static void upload_atlas(char prefix, int width, int height, int frames_per_page) {
    const int frames = 104;
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_R8, width, height, frames, 0,
                 GL_RED, GL_UNSIGNED_BYTE, NULL);
    check_gl("allocating wave texture array");
    for (int start = 0; start < frames; start += frames_per_page) {
        int count = frames - start;
        if (count > frames_per_page) count = frames_per_page;
        char path[64];
        snprintf(path, sizeof path, "resources/%c%02d.webp", prefix, start / frames_per_page);
        size_t bytes;
        unsigned char *file = read_file(path, &bytes);
        int w, h;
        if (!WebPGetInfo(file, bytes, &w, &h) || w != width || h != height * count)
            fail("invalid wave atlas dimensions in %s", path);
        uint8_t *pixels = WebPDecodeRGB(file, bytes, &w, &h);
        free(file);
        if (!pixels) fail("cannot decode %s", path);
        for (int i = 0; i < w*h; ++i) pixels[i] = pixels[i*3];
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, start, width, height, count,
                        GL_RED, GL_UNSIGNED_BYTE, pixels);
        WebPFree(pixels);
        check_gl(path);
    }
}

// The With ABI uses byte offsets into the same contiguous state as WebAssembly.
extern int wave_size(void);
extern int wave_spray_offset(void);
extern int wave_lip_offset(void);
extern int wave_columns_offset(void);
extern void wave_init(void *state);
extern void wave_step(void *state, double seconds, int width, int height);

enum {
    YT_BYTE = 16 * 16,
    SEA_BYTE = YT_BYTE + 1024 * 16,
    POINT_BYTE = SEA_BYTE + 3 * 128 * 128 * 16,
    MAX_POINTS = 49152,
    LIP_BYTES = 145 * 72 * 256,
    SPRAY_BYTES = 321595 * 12
};
enum { VOL, AER, LIP, VEL, YT, SEA, SKY, TEXTURE_COUNT };

typedef struct {
    SDL_Window *window;
    SDL_GLContext context;
    unsigned char *state;
    GLuint ocean, spray, vao, buffer, textures[TEXTURE_COUNT];
    GLint ocean_u, spray_u;
    int width, height;
} View;

static void load_state_data(unsigned char *state, int size, int offset, int count, const char *path) {
    if (offset < 0 || count > size - offset) fail("invalid engine offset for %s", path);
    size_t bytes;
    unsigned char *data = read_file(path, &bytes);
    if (bytes != (size_t)count) fail("wrong record size for %s", path);
    memcpy(state + offset, data, bytes);
    free(data);
}

static GLuint shader(GLenum stage, const char *file) {
    GLuint handle = glCreateShader(stage);
    unsigned char *body = read_file(file, NULL);
    const GLchar *source[] = {"#version 410 core\n", (const char *)body};
    glShaderSource(handle, 2, source, NULL);
    free(body);
    glCompileShader(handle);
    GLint ok;
    glGetShaderiv(handle, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[8192];
        glGetShaderInfoLog(handle, sizeof log, NULL, log);
        fail("compiling %s\n%s", file, log);
    }
    return handle;
}

static GLuint program(const char *vert, const char *frag, GLint *uniforms) {
    GLuint vs = shader(GL_VERTEX_SHADER, vert), fs = shader(GL_FRAGMENT_SHADER, frag);
    GLuint id = glCreateProgram();
    glAttachShader(id, vs);
    glAttachShader(id, fs);
    glLinkProgram(id);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok;
    glGetProgramiv(id, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[8192];
        glGetProgramInfoLog(id, sizeof log, NULL, log);
        fail("linking %s and %s\n%s", vert, frag, log);
    }
    *uniforms = glGetUniformLocation(id, "U[0]");
    if (*uniforms < 0) fail("%s lacks uniform U", vert);
    return id;
}

static void bind_textures(View *v) {
    static const char *const names[] = {"VOL", "AER", "LIP", "VEL", "YT", "SEA", "SKY"};
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glGenTextures(TEXTURE_COUNT, v->textures);
    glUseProgram(v->ocean);
    for (int unit = 0; unit < TEXTURE_COUNT; ++unit) {
        GLint loc = glGetUniformLocation(v->ocean, names[unit]);
        if (loc < 0) fail("missing sampler %s in ocean shader", names[unit]);
        glUniform1i(loc, unit);
        GLenum type = (unit < YT || unit == SEA) ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(type, v->textures[unit]);
        setup_sampler(type);
        switch (unit) {
        case VOL: upload_atlas('d', 1024, 2304, 7); break;
        case AER: upload_atlas('a', 512, 576, 28); break;
        case LIP:
            glTexImage3D(type, 0, GL_R8, 256, 72, 145, 0, GL_RED, GL_UNSIGNED_BYTE,
                         v->state + wave_lip_offset());
            break;
        case VEL: {
            size_t bytes;
            unsigned char *vel = read_file("resources/vel.bin", &bytes);
            if (bytes != 64 * 18 * 104 * 2) fail("wrong record size for resources/vel.bin");
            glTexImage3D(type, 0, GL_RG8, 64, 18, 104, 0, GL_RG, GL_UNSIGNED_BYTE, vel);
            free(vel);
            break;
        }
        case YT: glTexImage2D(type, 0, GL_RGBA32F, 1024, 1, 0, GL_RGBA, GL_FLOAT, NULL); break;
        case SEA:
            glTexParameteri(type, GL_TEXTURE_WRAP_S, GL_REPEAT);
            glTexParameteri(type, GL_TEXTURE_WRAP_T, GL_REPEAT);
            glTexImage3D(type, 0, GL_RGBA32F, 128, 128, 3, 0, GL_RGBA, GL_FLOAT, NULL);
            break;
        case SKY: {
            size_t bytes;
            unsigned char *sky = read_file("resources/sky.bin", &bytes);
            if (bytes != 208896) fail("wrong record size for resources/sky.bin");
            glTexImage2D(type, 0, GL_RGB32F, 256, 64, 0, GL_RGB, GL_FLOAT, sky);
            free(sky);
            break;
        }
        }
        check_gl(names[unit]);
    }
}

static void create_view(View *v, bool test) {
    if (SDL_Init(SDL_INIT_VIDEO) < 0) fail("SDL video: %s", SDL_GetError());
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_Rect desktop;
    if (SDL_GetDisplayUsableBounds(0, &desktop) < 0)
        fail("measuring display: %s", SDL_GetError());
    int fraction = test ? 2 : 3;
    v->window = SDL_CreateWindow("Waves", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                 desktop.w * fraction / 4, desktop.h * fraction / 4,
                                 SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!v->window) fail("creating window: %s", SDL_GetError());
    v->context = SDL_GL_CreateContext(v->window);
    if (!v->context) fail("OpenGL 4.1 required: %s", SDL_GetError());
    SDL_GL_SetSwapInterval(test ? 0 : 1);
    SDL_ShowWindow(v->window);
    SDL_PumpEvents();
    glClearColor(0.02f, 0.05f, 0.08f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    SDL_GL_SwapWindow(v->window);
    printf("OpenGL %s on %s\n", glGetString(GL_VERSION), glGetString(GL_RENDERER));
    int size = wave_size();
    if (size < POINT_BYTE + MAX_POINTS * 16) fail("engine state too small");
    v->state = calloc(1, size);
    if (!v->state) fail("cannot allocate engine state");
    load_state_data(v->state, size, wave_spray_offset(), SPRAY_BYTES, "resources/spray.bin");
    load_state_data(v->state, size, wave_lip_offset(), LIP_BYTES, "resources/lip.bin");
    load_state_data(v->state, size, wave_columns_offset(), 104 * 16 * 128 * 2, "data/columns.bin");
    wave_init(v->state);
    v->ocean = program("shaders/ocean.vert", "shaders/ocean.frag", &v->ocean_u);
    v->spray = program("shaders/spray.vert", "shaders/spray.frag", &v->spray_u);
    bind_textures(v);
    glGenVertexArrays(1, &v->vao);
    glBindVertexArray(v->vao);
    glGenBuffers(1, &v->buffer);
    glBindBuffer(GL_ARRAY_BUFFER, v->buffer);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, NULL);
    glEnable(GL_PROGRAM_POINT_SIZE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    check_gl("setting up renderer");
}

static void close_view(View *v) {
    glDeleteTextures(TEXTURE_COUNT, v->textures);
    glDeleteBuffers(1, &v->buffer);
    glDeleteVertexArrays(1, &v->vao);
    glDeleteProgram(v->ocean);
    glDeleteProgram(v->spray);
    free(v->state);
    SDL_GL_DeleteContext(v->context);
    SDL_DestroyWindow(v->window);
    SDL_Quit();
}

static void draw(View *v, double dt) {
    wave_step(v->state, dt, v->width, v->height);
    const float *u = (const float *)v->state;
    if (!(u[20] >= 0 && u[20] <= MAX_POINTS && u[20] == (int)u[20]))
        fail("invalid spray count");
    int points = (int)u[20];
    glViewport(0, 0, v->width, v->height);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glActiveTexture(GL_TEXTURE0 + YT);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1024, 1, GL_RGBA, GL_FLOAT, v->state + YT_BYTE);
    glActiveTexture(GL_TEXTURE0 + SEA);
    glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, 128, 128, 3, GL_RGBA, GL_FLOAT, v->state + SEA_BYTE);
    glUseProgram(v->ocean);
    glUniform4fv(v->ocean_u, 16, u);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    if (points > 0) {
        glUseProgram(v->spray);
        glUniform4fv(v->spray_u, 16, u);
        glBufferData(GL_ARRAY_BUFFER, points * 16, v->state + POINT_BYTE, GL_STREAM_DRAW);
        glEnable(GL_BLEND);
        glDepthMask(GL_FALSE);
        glDrawArrays(GL_POINTS, 0, points);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
    check_gl("drawing wave");
}

void with_panic_ref(const void *err) {
    (void)err;
    fprintf(stderr, "With bounds or arithmetic panic\n");
    abort();
}

static bool keep_running(void) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT ||
            (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_CLOSE))
            return false;
    }
    return true;
}

static void run(View *v) {
    Uint64 previous = SDL_GetPerformanceCounter();
    double frequency = (double)SDL_GetPerformanceFrequency();
    while (keep_running()) {
        Uint64 now = SDL_GetPerformanceCounter();
        double dt = (now - previous) / frequency;
        previous = now;
        SDL_GL_GetDrawableSize(v->window, &v->width, &v->height);
        if (v->width < 1 || v->height < 1 || SDL_GetWindowFlags(v->window) & SDL_WINDOW_MINIMIZED) {
            SDL_Delay(40);
            continue;
        }
        draw(v, dt < .1 ? dt : .1);
        SDL_GL_SwapWindow(v->window);
    }
}

// Save an opaque top-to-bottom PNG from OpenGL's bottom-to-top RGBA readback.
static void screenshot(const unsigned char *pixels, int width, int height, CFStringRef file) {
    size_t stride = 4 * (size_t)width, size = height * stride;
    unsigned char *top_down = malloc(size);
    if (!top_down) fail("cannot allocate PNG");
    for (int y = 0; y < height; ++y)
        memcpy(top_down + y * stride, pixels + (height-1-y) * stride, stride);
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, top_down, size, NULL);
    CGImageRef image = CGImageCreate(width, height, 8, 32, stride, space, kCGImageAlphaNoneSkipLast,
                                     provider, NULL, false, kCGRenderingIntentDefault);
    CFURLRef url = CFURLCreateWithFileSystemPath(NULL, file, kCFURLPOSIXPathStyle, false);
    CGImageDestinationRef dest = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, NULL);
    if (!image || !dest) fail("cannot create capture");
    CGImageDestinationAddImage(dest, image, NULL);
    if (!CGImageDestinationFinalize(dest)) fail("cannot save capture");
    CFRelease(dest);
    CFRelease(url);
    CGImageRelease(image);
    CGDataProviderRelease(provider);
    CGColorSpaceRelease(space);
    free(top_down);
}

static float capture(View *v, double dt, unsigned char *pixels) {
    SDL_PumpEvents();
    draw(v, dt);
    glReadBuffer(GL_BACK);
    glReadPixels(0, 0, v->width, v->height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    // Only submerged rays write zero depth, which also hides airborne spray.
    int count = v->width * v->height;
    float *depth = malloc(sizeof(float) * count);
    if (!depth) fail("cannot allocate depth capture");
    glReadPixels(0, 0, v->width, v->height, GL_DEPTH_COMPONENT, GL_FLOAT, depth);
    int wet = 0;
    for (int i = 0; i < count; ++i) wet += depth[i] == 0.0f;
    free(depth);
    check_gl("reading the back buffer");
    SDL_GL_SwapWindow(v->window);
    return (float)wet / count;
}

static int changed(const unsigned char *a, const unsigned char *b, int pixels) {
    int count = 0;
    for (int i = 0; i < pixels; ++i) {
        for (int channel = 0; channel < 3; ++channel) {
            int k = 4 * i + channel;
            if (abs(a[k] - b[k]) > 2) {
                ++count;
                break;
            }
        }
    }
    return count;
}

static void resize(View *v, int width, int height) {
    SDL_SetWindowSize(v->window, width, height);
    for (int i = 0; i < 100; ++i) {
        SDL_PumpEvents();
        int w, h;
        SDL_GetWindowSize(v->window, &w, &h);
        SDL_GL_GetDrawableSize(v->window, &v->width, &v->height);
        if (w == width && h == height && v->width > 0 && v->height > 0) return;
        SDL_Delay(10);
    }
    fail("window did not resize to %dx%d", width, height);
}

static void verify_frame(const View *v, const unsigned char *pixels) {
    const float *u = (const float *)v->state;
    GLint viewport[4];
    glGetIntegerv(GL_VIEWPORT, viewport);
    if (u[0] != v->width || u[1] != v->height ||
        viewport[0] || viewport[1] || viewport[2] != v->width || viewport[3] != v->height)
        fail("viewport or engine resolution does not fill the drawable");
    int low = 255, high = 0;
    for (int i = 0; i < v->width * v->height * 4; i += 4) {
        int level = (pixels[i] + 2 * pixels[i+1] + pixels[i+2]) / 4;
        if (level < low) low = level;
        if (level > high) high = level;
    }
    if (high - low < 20) fail("insufficient rendered contrast");
}

static void self_test(View *v) {
    if (!(SDL_GetWindowFlags(v->window) & SDL_WINDOW_SHOWN)) fail("window is hidden");
    int width, height;
    SDL_GetWindowSize(v->window, &width, &height);
    SDL_GL_GetDrawableSize(v->window, &v->width, &v->height);
    if (v->width < 1 || v->height < 1) fail("empty native drawable");
    int original_width = v->width, original_height = v->height;
    int pixels = v->width * v->height;
    unsigned char *start = malloc(pixels * 4), *after = malloc(pixels * 4);
    if (!start || !after) fail("cannot allocate native frame captures");
    const float *u = (const float *)v->state;
    if (capture(v, 0, start) > .01f || u[11] >= 0) fail("observer did not start above water");
    verify_frame(v, start);
    screenshot(start, v->width, v->height, CFSTR("out/native.png"));
    float initial_clock = u[3];
    for (int i = 0; i < 6; ++i) capture(v, .1, after);
    screenshot(after, v->width, v->height, CFSTR("out/native-break.png"));
    int motion = changed(start, after, pixels);
    if (u[3] == initial_clock || motion < pixels/100) fail("wave did not animate");

    for (int i = 6; i < 13; ++i) wave_step(v->state, .1, v->width, v->height);
    float submerged = capture(v, .1, after);
    verify_frame(v, after);
    printf("At 1.4s the water covers %.1f%% of the frame, estimated depth %.3fm\n", submerged*100, u[11]);
    if (submerged < .75f || u[11] < .2f || u[12] < .9f) fail("breaker missed the observer");
    screenshot(after, v->width, v->height, CFSTR("out/native-underwater.png"));
    for (int i = 14; i < 17; ++i) capture(v, .1, after);
    verify_frame(v, after);
    screenshot(after, v->width, v->height, CFSTR("out/native-rising.png"));
    for (int i = 17; i < 24; ++i) wave_step(v->state, .1, v->width, v->height);
    if (capture(v, .1, after) > .05f || u[11] > -.05 || u[12] > .1f)
        fail("observer did not resurface");
    verify_frame(v, after);
    resize(v, width * 2 / 3, height);
    int resized_width = v->width, resized_height = v->height;
    if (v->width >= original_width || v->height != original_height)
        fail("drawable did not follow window resize");
    capture(v, 0, after);
    verify_frame(v, after);
    resize(v, width, height);
    if (v->width != original_width || v->height != original_height)
        fail("drawable did not return to its initial dimensions");
    wave_init(v->state);
    capture(v, 0, after);
    int reset = changed(start, after, pixels);
    if (u[3] != initial_clock || reset > pixels/1000) fail("reinitialization differs by %d pixels", reset);
    printf("PASS native %dx%d motion=%d resized=%dx%d reset=%d out/native.png\n",
           v->width, v->height, motion, resized_width, resized_height, reset);
    free(start);
    free(after);
}

int main(int argc, char **argv) {
    bool test = argc == 2 && strcmp(argv[1], "--uat") == 0;
    if (argc != 1 && !test) {
        puts("Usage: ./out/bin/waves [--uat]");
        return argc == 2 && strcmp(argv[1], "--help") == 0 ? 0 : 1;
    }
    // Resolve assets relative to out/bin/waves, even when launched via Finder.
    char *base = SDL_GetBasePath();
    if (!base || chdir(base) != 0 || chdir("../..") != 0)
        fail("cannot locate project resources from the executable");
    SDL_free(base);
    View view = {0};
    create_view(&view, test);
    if (test) self_test(&view);
    else run(&view);
    close_view(&view);
    return 0;
}
