/*
 * gs_test.c: checks gs_translate.c against Mesa on Linux (not part of the DLL).
 * For each geometry shader given: translates it, compiles and links it with its
 * vertex and fragment shader, draws one point and checks the sprite it makes.
 *   cc -O1 -o gs_test gs_test.c -lEGL -lGL
 *   ./gs_test apexParticle.vert apexParticle.geo apexParticle.frag
 */
#include <EGL/egl.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gs_translate.c"

#define F(type, name) static type name;
#define FUNCS \
    F(PFNGLCREATESHADERPROC, CreateShader) F(PFNGLSHADERSOURCEPROC, ShaderSource) F(PFNGLCOMPILESHADERPROC, CompileShader) \
    F(PFNGLGETSHADERIVPROC, GetShaderiv) F(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog) F(PFNGLCREATEPROGRAMPROC, CreateProgram) \
    F(PFNGLATTACHSHADERPROC, AttachShader) F(PFNGLLINKPROGRAMPROC, LinkProgram) F(PFNGLGETPROGRAMIVPROC, GetProgramiv) \
    F(PFNGLGETPROGRAMINFOLOGPROC, GetProgramInfoLog) F(PFNGLUSEPROGRAMPROC, UseProgram) F(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) \
    F(PFNGLUNIFORM1FPROC, Uniform1f) F(PFNGLUNIFORM2FPROC, Uniform2f) F(PFNGLUNIFORM4FPROC, Uniform4f) F(PFNGLUNIFORM1IPROC, Uniform1i) \
    F(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) F(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer) F(PFNGLGENRENDERBUFFERSPROC, GenRenderbuffers) \
    F(PFNGLBINDRENDERBUFFERPROC, BindRenderbuffer) F(PFNGLRENDERBUFFERSTORAGEPROC, RenderbufferStorage) \
    F(PFNGLFRAMEBUFFERRENDERBUFFERPROC, FramebufferRenderbuffer) F(PFNGLMULTITEXCOORD4FARBPROC, MultiTexCoord4f)
FUNCS
#undef F

/* what the game puts in front of every shader file (from its log) */
static const char *k_prefix =
    "#ifndef __GLSL_CG_DATA_TYPES\n#  define half4 vec4\n#  define half3 vec3\n#  define half2 vec2\n#  define half float\n#endif\n"
    "#define WINDOWS \n#define SHADOWS \n#define ATI \n#define INSTANCE_HW_MAXCOUNT 400\n\n";

static char *slurp(const char *path)
{
    FILE *f = fopen(path, "rb");
    long n;
    char *s;
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    s = malloc((size_t)n + 1);
    if (fread(s, 1, (size_t)n, f) != (size_t)n) exit(2);
    s[n] = 0;
    fclose(f);
    return s;
}

static GLuint shader(GLenum type, const char *src, const char *what)
{
    GLuint s = CreateShader(type);
    GLint ok;
    char log[8192] = "";
    ShaderSource(s, 1, &src, NULL);
    CompileShader(s);
    GetShaderiv(s, GL_COMPILE_STATUS, &ok);
    GetShaderInfoLog(s, sizeof log, NULL, log);
    printf("  %-28s compile %s%s%s", what, ok ? "OK" : "FAILED", *log ? "\n" : "", log);
    if (!*log || log[strlen(log) - 1] != '\n') printf("\n");
    if (!ok) { printf("---- source ----\n%s\n----\n", src); exit(1); }
    return s;
}

int main(int argc, char **argv)
{
    EGLDisplay d;
    EGLConfig c;
    EGLint n, ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE };
    char *vs, *gs, *fs, *gs_src, *gs_out;
    GLuint p, fb, rb;
    GLint ok;
    char log[8192] = "";
    static unsigned char px[64 * 64 * 4];
    int lit = 0, x0 = 64, x1 = -1, y0 = 64, y1 = -1, i;

    if (argc < 4) { fprintf(stderr, "usage: gs_test vert geo frag\n"); return 2; }
    d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    eglInitialize(d, NULL, NULL);
    eglBindAPI(EGL_OPENGL_API);
    eglChooseConfig(d, ca, &c, 1, &n);
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, eglCreateContext(d, c, EGL_NO_CONTEXT, NULL));
#define F(type, name) name = (type)eglGetProcAddress("gl" #name);
    FUNCS
#undef F

    vs = malloc(strlen(k_prefix) + 8192); strcpy(vs, k_prefix); strcat(vs, slurp(argv[1]));
    fs = malloc(strlen(k_prefix) + 8192); strcpy(fs, k_prefix); strcat(fs, slurp(argv[3]));
    gs_src = slurp(argv[2]);
    gs = malloc(strlen(k_prefix) + strlen(gs_src) + 1); strcpy(gs, k_prefix); strcat(gs, gs_src);
    gs_out = gs_translate(gs, GS_POINTS, GS_TRIANGLE_STRIP, 4);
    if (!gs_out) { printf("not recognised as a geometry_shader4 shader\n"); return 1; }
    printf("%s\n", argv[2]);

    p = CreateProgram();
    AttachShader(p, shader(GL_VERTEX_SHADER, vs, "vertex (GLSL 1.10, as is)"));
    AttachShader(p, shader(GL_GEOMETRY_SHADER, gs_out, "geometry (translated)"));
    AttachShader(p, shader(GL_FRAGMENT_SHADER, fs, "fragment (GLSL 1.10, as is)"));
    LinkProgram(p);
    GetProgramiv(p, GL_LINK_STATUS, &ok);
    GetProgramInfoLog(p, sizeof log, NULL, log);
    printf("  link %s %s\n", ok ? "OK" : "FAILED", log);
    if (!ok) return 1;

    /* draw one particle at the centre of a 64x64 target and look at what comes out */
    GenFramebuffers(1, &fb); BindFramebuffer(GL_FRAMEBUFFER, fb);
    GenRenderbuffers(1, &rb); BindRenderbuffer(GL_RENDERBUFFER, rb);
    RenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 64, 64);
    FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
    glViewport(0, 0, 64, 64);
    glClearColor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT);
    UseProgram(p);
#define SETF(name, ...) do { GLint l = GetUniformLocation(p, name); if (l >= 0) __VA_ARGS__; } while (0)
    SETF("averageLight", Uniform4f(l, 1, 1, 1, 1));
    SETF("subTextureSize", Uniform1f(l, 1.0f));
    SETF("DensityScale", Uniform1f(l, 1.0f));
    SETF("RandomScale", Uniform2f(l, 0.2f, 0.2f));
    SETF("BaseScale", Uniform2f(l, 1.0f, 1.0f));
    SETF("RotationRate", Uniform1f(l, 0.0f));
    SETF("FadeTimeWeight", Uniform2f(l, 100.0f, 100.0f));
    SETF("OffsetRadius_Weight", Uniform2f(l, 0.0f, 0.0f));
    SETF("diffuseMap", Uniform1i(l, 0));
    /* the fragment shader samples texture 0; leave it incomplete -> (0,0,0,1) in compatibility contexts,
       so draw with a white 1x1 texture instead */
    {
        GLuint t; unsigned char white[4] = { 255, 255, 255, 255 };
        glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    }
    glMatrixMode(GL_PROJECTION); glLoadIdentity(); glMatrixMode(GL_MODELVIEW); glLoadIdentity();
    glBegin(GL_POINTS);
    glColor4f(1, 1, 1, 1);
    MultiTexCoord4f(GL_TEXTURE2, 1, 0, 0, 0);     /* density */
    MultiTexCoord4f(GL_TEXTURE3, 0.5f, 0, 0, 0);  /* life */
    MultiTexCoord4f(GL_TEXTURE4, 0.1f, 0.3f, 0.5f, 0); /* velocity (sparks: a streak along it, not edge-on to the camera) */
    MultiTexCoord4f(GL_TEXTURE5, 3, 0, 0, 0);     /* particle index */
    glVertex3f(0, 0, 0);
    glEnd();
    glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, px);
    for (i = 0; i < 64 * 64; ++i)
        if (px[4 * i + 3] || px[4 * i]) {
            int x = i % 64, y = i / 64;
            ++lit;
            if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y;
        }
    printf("  one particle drawn: %d pixels lit, box x %d..%d y %d..%d, GL error 0x%x\n", lit, x0, x1, y0, y1, glGetError());
    return lit ? 0 : 1;
}
