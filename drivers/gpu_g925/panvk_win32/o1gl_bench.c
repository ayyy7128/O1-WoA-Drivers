/*
 * o1gl_bench.c - OpenGL 2.0+ / 4.6 Hardware Verifier & FurMark-Style 3D Donut Stress Benchmark
 *                for Xiaomi Pad 7 Ultra (jinghu / XRING O1 / Immortalis-G925 MC16)
 *                via Windows opengl32.dll -> Mesa Zink WGL ICD -> vulkan-1.dll -> PanVK v13 -> o1gpu.sys
 *
 * Compiles cleanly for BOTH native ARM64 (o1gl_bench_arm64.exe) and 32-bit x86 WOW64 (o1gl_bench_x86.exe).
 * Usage:
 *   o1gl_bench_x86.exe              Live 800x600 GLSL Raymarched Donut (ESC to exit)
 *   o1gl_bench_x86.exe --selftest   8-second automated GLSL Donut stress + log to C:\Windows\O1Drivers\o1gl_bench.log
 *
 * SPDX-License-Identifier: MIT
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

#ifndef GL_FRAGMENT_SHADER
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER   0x8B31
#define GL_COMPILE_STATUS  0x8B81
#define GL_LINK_STATUS     0x8B82
#endif

typedef char GLchar;
typedef GLuint (APIENTRY *PFN_glCreateShader)(GLenum);
typedef void   (APIENTRY *PFN_glShaderSource)(GLuint, GLsizei, const GLchar **, const GLint *);
typedef void   (APIENTRY *PFN_glCompileShader)(GLuint);
typedef void   (APIENTRY *PFN_glGetShaderiv)(GLuint, GLenum, GLint *);
typedef void   (APIENTRY *PFN_glGetShaderInfoLog)(GLuint, GLsizei, GLsizei *, GLchar *);
typedef GLuint (APIENTRY *PFN_glCreateProgram)(void);
typedef void   (APIENTRY *PFN_glAttachShader)(GLuint, GLuint);
typedef void   (APIENTRY *PFN_glLinkProgram)(GLuint);
typedef void   (APIENTRY *PFN_glGetProgramiv)(GLuint, GLenum, GLint *);
typedef void   (APIENTRY *PFN_glUseProgram)(GLuint);
typedef GLint  (APIENTRY *PFN_glGetUniformLocation)(GLuint, const GLchar *);
typedef void   (APIENTRY *PFN_glUniform1f)(GLint, GLfloat);
typedef void   (APIENTRY *PFN_glUniform2f)(GLint, GLfloat, GLfloat);

static FILE *g_log = NULL;
static volatile int g_quit = 0;

static void logf_both(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    fflush(stdout);
    if (g_log) {
        va_start(ap, fmt);
        vfprintf(g_log, fmt, ap);
        va_end(ap);
        fflush(g_log);
    }
}

static LRESULT CALLBACK bench_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_CLOSE || msg == WM_DESTROY || (msg == WM_KEYDOWN && wp == VK_ESCAPE)) {
        g_quit = 1;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static const char *kVertSrc =
    "#version 120\n"
    "varying vec2 vUV;\n"
    "void main() {\n"
    "    vUV = gl_Vertex.xy;\n"
    "    gl_Position = vec4(gl_Vertex.xy, 0.0, 1.0);\n"
    "}\n";

/* Heavy FurMark-inspired animated 3D furry torus raymarcher (loads all 16 Immortalis-G925 cores!) */
static const char *kFragSrc =
    "#version 120\n"
    "uniform float uTime;\n"
    "uniform vec2  uRes;\n"
    "varying vec2  vUV;\n"
    "float sdTorus(vec3 p, vec2 t) {\n"
    "    vec2 q = vec2(length(p.xz) - t.x, p.y);\n"
    "    return length(q) - t.y;\n"
    "}\n"
    "float mapScene(vec3 p) {\n"
    "    float c = cos(uTime * 0.8), s = sin(uTime * 0.8);\n"
    "    p.xz = mat2(c, -s, s, c) * p.xz;\n"
    "    p.yz = mat2(cos(0.55), -sin(0.55), sin(0.55), cos(0.55)) * p.yz;\n"
    "    float fur = 0.035 * sin(p.x * 28.0 + uTime * 3.0) * cos(p.y * 28.0) * sin(p.z * 28.0);\n"
    "    return sdTorus(p, vec2(0.85, 0.34)) + fur;\n"
    "}\n"
    "void main() {\n"
    "    vec2 uv = vUV * vec2(uRes.x / uRes.y, 1.0);\n"
    "    vec3 ro = vec3(0.0, 0.0, 2.35);\n"
    "    vec3 rd = normalize(vec3(uv, -1.65));\n"
    "    float t = 0.0;\n"
    "    float hit = 0.0;\n"
    "    for (int i = 0; i < 64; ++i) {\n"
    "        vec3 p = ro + rd * t;\n"
    "        float d = mapScene(p);\n"
    "        if (d < 0.0025) { hit = 1.0; break; }\n"
    "        if (t > 5.0) break;\n"
    "        t += d * 0.65;\n"
    "    }\n"
    "    vec3 col = vec3(0.03, 0.04, 0.08) + 0.06 * vec3(uv.y + 0.5);\n"
    "    if (hit > 0.5) {\n"
    "        vec3 p = ro + rd * t;\n"
    "        vec2 e = vec2(0.003, 0.0);\n"
    "        vec3 n = normalize(vec3(\n"
    "            mapScene(p + e.xyy) - mapScene(p - e.xyy),\n"
    "            mapScene(p + e.yxy) - mapScene(p - e.yxy),\n"
    "            mapScene(p + e.yyx) - mapScene(p - e.yyx)));\n"
    "        vec3 l = normalize(vec3(0.6, 0.8, 0.7));\n"
    "        float diff = max(dot(n, l), 0.0);\n"
    "        float rim  = pow(1.0 - max(dot(n, -rd), 0.0), 2.5);\n"
    "        float pat  = 0.5 + 0.5 * sin(p.x * 22.0 + p.y * 18.0 + uTime * 2.0);\n"
    "        vec3 furCol = mix(vec3(0.95, 0.42, 0.05), vec3(1.0, 0.82, 0.18), pat);\n"
    "        col = furCol * (0.22 + 0.88 * diff) + vec3(1.0, 0.55, 0.15) * rim * 0.75;\n"
    "    }\n"
    "    gl_FragColor = vec4(col, 1.0);\n"
    "}\n";

int main(int argc, char **argv) {
    int selftest = 0;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--selftest") == 0) selftest = 1;
    }

#ifdef _WIN64
    const char *arch = "ARM64";
    const char *logPath = "C:\\Windows\\O1Drivers\\o1gl_bench_arm64.log";
#else
    const char *arch = "x86-WOW64";
    const char *logPath = "C:\\Windows\\O1Drivers\\o1gl_bench_x86.log";
#endif

    g_log = fopen(logPath, "w");
    logf_both("=== o1gl_bench (%s) - OpenGL on Mesa Zink -> PanVK v13 -> Immortalis-G925 MC16 ===\n", arch);

    WNDCLASSEXA wc = {
        .cbSize = sizeof(wc),
        .style = CS_OWNDC,
        .lpfnWndProc = bench_wndproc,
        .hInstance = GetModuleHandleA(NULL),
        .lpszClassName = "O1GLBenchCls",
    };
    RegisterClassExA(&wc);

    int W = 800, H = 600;
    HWND hwnd = CreateWindowExA(0, "O1GLBenchCls",
        "Xiaomi Pad 7 Ultra - OpenGL 4.6 Zink + PanVK v13 Donut Benchmark",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE, 120, 80, W, H, NULL, NULL, wc.hInstance, NULL);
    if (!hwnd) {
        logf_both("FAIL: CreateWindowExA err=%lu\n", GetLastError());
        if (g_log) fclose(g_log);
        return 1;
    }

    HDC hdc = GetDC(hwnd);
    PIXELFORMATDESCRIPTOR pfd;
    memset(&pfd, 0, sizeof(pfd));
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.iLayerType = PFD_MAIN_PLANE;

    int pf = ChoosePixelFormat(hdc, &pfd);
    if (pf == 0 || !SetPixelFormat(hdc, pf, &pfd)) {
        logf_both("FAIL: Choose/SetPixelFormat pf=%d err=%lu\n", pf, GetLastError());
        if (g_log) fclose(g_log);
        return 2;
    }

    HGLRC hrc = wglCreateContext(hdc);
    if (!hrc || !wglMakeCurrent(hdc, hrc)) {
        logf_both("FAIL: wglCreateContext/MakeCurrent err=%lu\n", GetLastError());
        if (g_log) fclose(g_log);
        return 3;
    }

    const char *vendor   = (const char *)glGetString(GL_VENDOR);
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    const char *version  = (const char *)glGetString(GL_VERSION);
    logf_both("[GL] VENDOR   : %s\n", vendor ? vendor : "(null)");
    logf_both("[GL] RENDERER : %s\n", renderer ? renderer : "(null)");
    logf_both("[GL] VERSION  : %s\n", version ? version : "(null)");

    PFN_glCreateShader       pCreateShader       = (PFN_glCreateShader)wglGetProcAddress("glCreateShader");
    PFN_glShaderSource       pShaderSource       = (PFN_glShaderSource)wglGetProcAddress("glShaderSource");
    PFN_glCompileShader      pCompileShader      = (PFN_glCompileShader)wglGetProcAddress("glCompileShader");
    PFN_glGetShaderiv        pGetShaderiv        = (PFN_glGetShaderiv)wglGetProcAddress("glGetShaderiv");
    PFN_glGetShaderInfoLog   pGetShaderInfoLog   = (PFN_glGetShaderInfoLog)wglGetProcAddress("glGetShaderInfoLog");
    PFN_glCreateProgram      pCreateProgram      = (PFN_glCreateProgram)wglGetProcAddress("glCreateProgram");
    PFN_glAttachShader       pAttachShader       = (PFN_glAttachShader)wglGetProcAddress("glAttachShader");
    PFN_glLinkProgram        pLinkProgram        = (PFN_glLinkProgram)wglGetProcAddress("glLinkProgram");
    PFN_glGetProgramiv       pGetProgramiv       = (PFN_glGetProgramiv)wglGetProcAddress("glGetProgramiv");
    PFN_glUseProgram         pUseProgram         = (PFN_glUseProgram)wglGetProcAddress("glUseProgram");
    PFN_glGetUniformLocation pGetUniformLocation = (PFN_glGetUniformLocation)wglGetProcAddress("glGetUniformLocation");
    PFN_glUniform1f          pUniform1f          = (PFN_glUniform1f)wglGetProcAddress("glUniform1f");
    PFN_glUniform2f          pUniform2f          = (PFN_glUniform2f)wglGetProcAddress("glUniform2f");

    GLuint prog = 0;
    GLint locTime = -1, locRes = -1;
    if (pCreateShader && pCreateProgram && pUseProgram) {
        GLuint vs = pCreateShader(GL_VERTEX_SHADER);
        pShaderSource(vs, 1, &kVertSrc, NULL);
        pCompileShader(vs);
        GLint okV = 0; pGetShaderiv(vs, GL_COMPILE_STATUS, &okV);

        GLuint fs = pCreateShader(GL_FRAGMENT_SHADER);
        pShaderSource(fs, 1, &kFragSrc, NULL);
        pCompileShader(fs);
        GLint okF = 0; pGetShaderiv(fs, GL_COMPILE_STATUS, &okF);
        if (!okF && pGetShaderInfoLog) {
            char buf[512]; GLsizei len = 0;
            pGetShaderInfoLog(fs, sizeof(buf) - 1, &len, buf);
            buf[len] = 0;
            logf_both("[GL] Frag compile err: %s\n", buf);
        }

        if (okV && okF) {
            prog = pCreateProgram();
            pAttachShader(prog, vs);
            pAttachShader(prog, fs);
            pLinkProgram(prog);
            GLint okP = 0; pGetProgramiv(prog, GL_LINK_STATUS, &okP);
            if (okP) {
                locTime = pGetUniformLocation(prog, "uTime");
                locRes  = pGetUniformLocation(prog, "uRes");
                logf_both("[GL] GLSL 1.20 Raymarched 3D Donut Shader COMPILED & LINKED OK!\n");
            } else {
                prog = 0;
                logf_both("[GL] Program link FAILED\n");
            }
        }
    } else {
        logf_both("[GL] OpenGL 2.0 shader entrypoints NOT available (running on GDI 1.1 fallback!)\n");
    }

    LARGE_INTEGER freq, t0, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    uint32_t frames = 0;

    while (!g_quit) {
        MSG msg;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { g_quit = 1; break; }
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (g_quit) break;

        RECT rc; GetClientRect(hwnd, &rc);
        int cw = rc.right - rc.left; if (cw < 1) cw = 1;
        int ch = rc.bottom - rc.top; if (ch < 1) ch = 1;
        glViewport(0, 0, cw, ch);
        glClearColor(0.05f, 0.06f, 0.10f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        QueryPerformanceCounter(&now);
        float sec = (float)(now.QuadPart - t0.QuadPart) / (float)freq.QuadPart;
        if (prog && pUseProgram) {
            pUseProgram(prog);
            if (locTime >= 0) pUniform1f(locTime, sec);
            if (locRes >= 0)  pUniform2f(locRes, (float)cw, (float)ch);
        }

        glBegin(GL_QUADS);
        glColor3f(1.0f, 0.4f, 0.1f); glVertex2f(-1.0f, -1.0f);
        glColor3f(0.1f, 0.9f, 0.4f); glVertex2f( 1.0f, -1.0f);
        glColor3f(0.2f, 0.5f, 1.0f); glVertex2f( 1.0f,  1.0f);
        glColor3f(0.9f, 0.8f, 0.2f); glVertex2f(-1.0f,  1.0f);
        glEnd();
        glFinish();
        SwapBuffers(hdc);
        frames++;

        if (selftest && sec >= 8.0f) break;
    }

    QueryPerformanceCounter(&now);
    double elapsed = (double)(now.QuadPart - t0.QuadPart) / (double)freq.QuadPart;
    logf_both("[GL] DONE frames=%u elapsed=%.2fs avg_fps=%.1f shader_ok=%d\n",
              frames, elapsed, elapsed > 0.0 ? (double)frames / elapsed : 0.0, prog ? 1 : 0);

    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(hrc);
    ReleaseDC(hwnd, hdc);
    DestroyWindow(hwnd);
    if (g_log) fclose(g_log);
    return (prog != 0 && frames > 0) ? 0 : 4;
}
