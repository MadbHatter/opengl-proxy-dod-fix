/*
 * gs4_wintest.c: uses the proxy opengl32.dll next to it the way Darkest of Days
 * does (EXT_geometry_shader4 in GL_EXTENSIONS, functions from wglGetProcAddress,
 * glProgramParameteriEXT before linking) and draws one APEX particle in a
 * hidden window. Not part of the DLL. Run under Wine with the game's shaders:
 *   gs4_wintest.exe apexParticle.vert apexParticle.geo apexParticle.frag
 */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef GLuint(APIENTRY *PFN_CreateShader)(GLenum);
typedef GLuint(APIENTRY *PFN_CreateProgram)(void);
typedef void(APIENTRY *PFN_ShaderSource)(GLuint, int, const char *const *, const GLint *);
typedef void(APIENTRY *PFN_U)(GLuint);
typedef void(APIENTRY *PFN_UU)(GLuint, GLuint);
typedef void(APIENTRY *PFN_UEI)(GLuint, GLenum, GLint);
typedef void(APIENTRY *PFN_UEP)(GLuint, GLenum, GLint *);
typedef void(APIENTRY *PFN_Log)(GLuint, int, int *, char *);
typedef GLint(APIENTRY *PFN_Loc)(GLuint, const char *);
typedef void(APIENTRY *PFN_1f)(GLint, float);
typedef void(APIENTRY *PFN_2f)(GLint, float, float);
typedef void(APIENTRY *PFN_4f)(GLint, float, float, float, float);
typedef void(APIENTRY *PFN_MT)(GLenum, float, float, float, float);

static const char *k_prefix =
    "#ifndef __GLSL_CG_DATA_TYPES\n#  define half4 vec4\n#  define half3 vec3\n#  define half2 vec2\n#  define half float\n#endif\n"
    "#define WINDOWS \n#define SHADOWS \n#define ATI \n#define INSTANCE_HW_MAXCOUNT 400\n\n";

static char *slurp(const char *path)
{
    FILE *f = fopen(path, "rb");
    long n;
    char *s;
    if (!f) { printf("cannot open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    s = malloc((size_t)n + 1);
    if (fread(s, 1, (size_t)n, f) != (size_t)n) exit(2);
    s[n] = 0;
    fclose(f);
    return s;
}

#define GET(type, name) type name = (type)wglGetProcAddress(#name); if (!name) { printf("no %s\n", #name); return 1; }

int main(int argc, char **argv)
{
    HWND w;
    HDC dc;
    HGLRC rc;
    PIXELFORMATDESCRIPTOR pfd = { sizeof pfd, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32 };
    const char *ext, *srcs[2];
    GLuint vs, gs, fs, p, tex;
    GLint ok, l;
    char log[4096];
    static unsigned char px[64 * 64 * 4];
    unsigned char white[4] = { 255, 255, 255, 255 };
    int i, lit = 0;

    if (argc < 4) { printf("usage: gs4_wintest vert geo frag\n"); return 2; }
    w = CreateWindowA("STATIC", "gs4", WS_POPUP, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
    dc = GetDC(w);
    SetPixelFormat(dc, ChoosePixelFormat(dc, &pfd), &pfd);
    rc = wglCreateContext(dc);
    wglMakeCurrent(dc, rc);
    printf("GL %s, %s\n", glGetString(GL_VERSION), glGetString(GL_RENDERER));
    ext = (const char *)glGetString(GL_EXTENSIONS);
    printf("EXT_geometry_shader4 in GL_EXTENSIONS: %s\n", strstr(ext, "EXT_geometry_shader4") ? "yes" : "NO");
    {
        GET(PFN_CreateShader, glCreateShaderObjectARB) GET(PFN_ShaderSource, glShaderSourceARB) GET(PFN_U, glCompileShaderARB)
        GET(PFN_CreateProgram, glCreateProgramObjectARB) GET(PFN_UU, glAttachObjectARB) GET(PFN_U, glLinkProgramARB)
        GET(PFN_UEI, glProgramParameteriEXT) GET(PFN_UEP, glGetShaderiv) GET(PFN_UEP, glGetProgramiv) GET(PFN_Log, glGetProgramInfoLog)
        GET(PFN_U, glUseProgramObjectARB) GET(PFN_Loc, glGetUniformLocation) GET(PFN_1f, glUniform1f) GET(PFN_2f, glUniform2f)
        GET(PFN_4f, glUniform4f) GET(PFN_MT, glMultiTexCoord4f) GET(PFN_U, glDeleteObjectARB)
        vs = glCreateShaderObjectARB(0x8B31); gs = glCreateShaderObjectARB(0x8DD9); fs = glCreateShaderObjectARB(0x8B30);
        srcs[0] = k_prefix; srcs[1] = slurp(argv[1]); glShaderSourceARB(vs, 2, srcs, NULL); glCompileShaderARB(vs);
        srcs[1] = slurp(argv[2]); glShaderSourceARB(gs, 2, srcs, NULL); glCompileShaderARB(gs);
        glGetShaderiv(gs, 0x8B81, &ok); printf("geometry shader compile status: %d\n", ok);
        srcs[1] = slurp(argv[3]); glShaderSourceARB(fs, 2, srcs, NULL); glCompileShaderARB(fs); printf("step fs\n"); fflush(stdout);
        p = glCreateProgramObjectARB(); printf("step program %u\n", p); fflush(stdout);
        glAttachObjectARB(p, vs); glAttachObjectARB(p, gs); glAttachObjectARB(p, fs);
        printf("step attached\n"); fflush(stdout);
        if (argc < 5 || strcmp(argv[4], "noparams")) {   /* "noparams": like Darkest of Days on Mesa, which never sets the layout */
        glProgramParameteriEXT(p, 0x8DDB, GL_POINTS);          /* GEOMETRY_INPUT_TYPE */
        glProgramParameteriEXT(p, 0x8DDC, GL_TRIANGLE_STRIP);  /* GEOMETRY_OUTPUT_TYPE */
        glProgramParameteriEXT(p, 0x8DDA, 4);                  /* GEOMETRY_VERTICES_OUT */
        }
        printf("step params\n"); fflush(stdout); glLinkProgramARB(p); printf("step linked\n"); fflush(stdout);
        glGetProgramiv(p, 0x8B82, &ok); log[0] = 0; glGetProgramInfoLog(p, sizeof log, NULL, log);
        printf("link status: %d %s\n", ok, log);
        if (!ok) return 1;
        glViewport(0, 0, 64, 64); glClearColor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT);
        glGenTextures(1, &tex); glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glUseProgramObjectARB(p);
        if ((l = glGetUniformLocation(p, "averageLight")) >= 0) glUniform4f(l, 1, 1, 1, 1);
        if ((l = glGetUniformLocation(p, "subTextureSize")) >= 0) glUniform1f(l, 1);
        if ((l = glGetUniformLocation(p, "DensityScale")) >= 0) glUniform1f(l, 1);
        if ((l = glGetUniformLocation(p, "RandomScale")) >= 0) glUniform2f(l, 0.2f, 0.2f);
        if ((l = glGetUniformLocation(p, "BaseScale")) >= 0) glUniform2f(l, 1, 1);
        if ((l = glGetUniformLocation(p, "FadeTimeWeight")) >= 0) glUniform2f(l, 100, 100);
        glBegin(GL_POINTS);
        glColor4f(1, 1, 1, 1);
        glMultiTexCoord4f(0x84C2, 1, 0, 0, 0); glMultiTexCoord4f(0x84C3, 0.5f, 0, 0, 0);
        glMultiTexCoord4f(0x84C4, 0.1f, 0.3f, 0.5f, 0); glMultiTexCoord4f(0x84C5, 3, 0, 0, 0);
        glVertex3f(0, 0, 0);
        glEnd();
        glFinish();
        glReadBuffer(GL_BACK);
        glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, px);
        for (i = 0; i < 64 * 64; ++i) lit += px[4 * i] != 0;
        printf("one particle drawn: %d pixels lit, GL error 0x%x\n", lit, glGetError());
        glDeleteObjectARB(p); glDeleteObjectARB(gs);
    }
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(rc);
    return lit ? 0 : 1;
}
