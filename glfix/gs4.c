/*
 * gs4.c: GL_EXT_geometry_shader4 on top of core geometry shaders, for drivers
 * that have OpenGL 3.2 but not the old extension (Mesa).
 *
 * Darkest of Days draws its APEX smoke and spark sprites with geometry shaders
 * and only if GL_EXTENSIONS lists EXT_geometry_shader4 (checks at exe
 * 0x4F8A90, used at 0x50CD96 when loading shaders and at 0x48E995 when
 * drawing). Without it the particles are simulated but never drawn.
 *
 * Here:
 *  - glGetString(GL_EXTENSIONS) also lists GL_EXT_geometry_shader4 when the
 *    driver has core geometry shaders (OpenGL 3.2 or newer) but not the extension;
 *  - geometry shader sources are kept and compiled as GLSL 1.50 (gs_translate.c),
 *    with the input/output types and vertex count the game sets with
 *    glProgramParameteriEXT; they are recompiled at glLinkProgram if those
 *    differ from what the shader was last compiled with;
 *  - glProgramParameteriEXT/ARB and glFramebufferTexture{,Layer,Face}EXT/ARB
 *    map to their core equivalents.
 * Everything else, including every non-geometry shader, passes through untouched.
 * DOD_GLFIX_NO_GS4=1 turns all of it off.
 * Included by glfix.c (uses its REAL(), log_msg and GL typedefs).
 */
#include "gs_translate.c"

#define GL_VERSION 0x1F02
#define GL_GEOMETRY_SHADER 0x8DD9
#define GL_GEOMETRY_VERTICES_OUT 0x8DDA
#define GL_GEOMETRY_INPUT_TYPE 0x8DDB
#define GL_GEOMETRY_OUTPUT_TYPE 0x8DDC
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_TEXTURE_CUBE_MAP_POSITIVE_X 0x8515

typedef char GLchar;
typedef unsigned int GLhandle;   /* GLhandleARB is an unsigned int on Windows */

typedef GLuint(APIENTRY *PFN_CreateShader)(GLenum);
typedef void(APIENTRY *PFN_ShaderSource)(GLuint, int, const GLchar *const *, const GLint *);
typedef void(APIENTRY *PFN_CompileShader)(GLuint);
typedef void(APIENTRY *PFN_AttachShader)(GLuint, GLuint);
typedef void(APIENTRY *PFN_LinkProgram)(GLuint);
typedef void(APIENTRY *PFN_ProgramParameteri)(GLuint, GLenum, GLint);
typedef void(APIENTRY *PFN_GetShaderiv)(GLuint, GLenum, GLint *);
typedef void(APIENTRY *PFN_GetProgramiv)(GLuint, GLenum, GLint *);
typedef void(APIENTRY *PFN_GetInfoLog)(GLuint, int, int *, GLchar *);
typedef void(APIENTRY *PFN_FramebufferTexture)(GLenum, GLenum, GLuint, GLint);
typedef void(APIENTRY *PFN_FramebufferTextureLayer)(GLenum, GLenum, GLuint, GLint, GLint);

static int gs4_state;             /* 0 = not decided, 1 = emulating, -1 = off */
static char *gs4_extensions;      /* the driver's list plus GL_EXT_geometry_shader4 */
static unsigned long gs4_compiles, gs4_recompiles, gs4_links_ok, gs4_links_failed, gs4_guessed;

/* real functions, by name, resolved through the real wglGetProcAddress */
enum { R_CreateShader, R_CreateShaderObjectARB, R_ShaderSource, R_ShaderSourceARB, R_CompileShader, R_CompileShaderARB,
       R_AttachShader, R_AttachObjectARB, R_LinkProgram, R_LinkProgramARB, R_GetShaderiv, R_GetShaderInfoLog,
       R_GetProgramiv, R_GetProgramInfoLog, R_ProgramParameteri, R_FramebufferTexture, R_FramebufferTextureLayer,
       R_DeleteShader, R_DeleteProgram, R_DeleteObjectARB, R_DetachShader, R_DetachObjectARB, R_COUNT };
static const char *const gs4_real_names[R_COUNT] = {
    "glCreateShader", "glCreateShaderObjectARB", "glShaderSource", "glShaderSourceARB", "glCompileShader", "glCompileShaderARB",
    "glAttachShader", "glAttachObjectARB", "glLinkProgram", "glLinkProgramARB", "glGetShaderiv", "glGetShaderInfoLog",
    "glGetProgramiv", "glGetProgramInfoLog", "glProgramParameteri", "glFramebufferTexture", "glFramebufferTextureLayer",
    "glDeleteShader", "glDeleteProgram", "glDeleteObjectARB", "glDetachShader", "glDetachObjectARB",
};
static void *gs4_real[R_COUNT];
static int gs4_real_done[R_COUNT];

static void *gs4_fn(int i)
{
    if (!gs4_real_done[i]) {
        gs4_real[i] = REAL(wglGetProcAddress, PFN_GetProcAddress)(gs4_real_names[i]);
        gs4_real_done[i] = 1;
    }
    return gs4_real[i];
}
#define RF(name, type) ((type)gs4_fn(R_##name))

/* geometry shaders: the game's source and what it was last compiled with */
#define GS4_MAX 256
static struct gs4_shader { GLuint id; char *src; unsigned in, out; int vout; int compiled; } gs4_sh[GS4_MAX];
static int gs4_nsh;
/* programs: their glProgramParameteriEXT values (EXT defaults: triangles in, triangle strip out, 0 vertices) */
static struct gs4_prog { GLuint id; unsigned in, out; int vout; } gs4_pr[GS4_MAX];
static int gs4_npr;
/* which geometry shader is attached to which program */
static struct { GLuint prog, sh; } gs4_at[GS4_MAX];
static int gs4_nat;

static struct gs4_shader *gs4_find_sh(GLuint id)
{
    int i;
    for (i = 0; i < gs4_nsh; ++i)
        if (gs4_sh[i].id == id) return &gs4_sh[i];
    return NULL;
}

static struct gs4_prog *gs4_find_pr(GLuint id, int add)
{
    int i;
    for (i = 0; i < gs4_npr; ++i)
        if (gs4_pr[i].id == id) return &gs4_pr[i];
    if (!add) return NULL;
    if (gs4_npr == GS4_MAX) i = GS4_MAX - 1; else i = gs4_npr++;   /* full: reuse the last slot */
    gs4_pr[i].id = id; gs4_pr[i].in = GS_TRIANGLES; gs4_pr[i].out = GS_TRIANGLE_STRIP; gs4_pr[i].vout = 0;
    return &gs4_pr[i];
}

static int gs4_on(void)
{
    if (gs4_state == 0) {
        const char *v = (const char *)REAL(glGetString, PFN_GetString)(GL_VERSION);
        int major = 0, minor = 0;
        char env[8];
        if (GetEnvironmentVariableA("DOD_GLFIX_NO_GS4", env, sizeof env) && env[0] == '1') {
            gs4_state = -1;
            log_msg("geometry_shader4: off (DOD_GLFIX_NO_GS4=1)\n");
        } else if (!v || sscanf(v, "%d.%d", &major, &minor) != 2) {
            return 0;   /* no current context yet: decide on a later call */
        } else if (has_extension("GL_EXT_geometry_shader4")) {
            gs4_state = -1;
            log_msg("geometry_shader4: the driver has it, nothing to do\n");
        } else if (major * 10 + minor < 32 || !gs4_fn(R_CreateShader) || !gs4_fn(R_ShaderSource)) {
            gs4_state = -1;
            log_msg("geometry_shader4: OpenGL %s has no core geometry shaders, left off\n", v);
        } else {
            const char *e = (const char *)REAL(glGetString, PFN_GetString)(GL_EXTENSIONS);
            size_t n = e ? strlen(e) : 0;
            gs4_extensions = malloc(n + 32);
            memcpy(gs4_extensions, e ? e : "", n);
            strcpy(gs4_extensions + n, (n && e[n - 1] != ' ') ? " GL_EXT_geometry_shader4" : "GL_EXT_geometry_shader4");
            gs4_state = 1;
            log_msg("geometry_shader4: emulated on OpenGL %s (shaders rewritten as GLSL 1.50)\n", v);
        }
    }
    return gs4_state > 0;
}

/* (re)compiles a geometry shader with the given layout */
static void gs4_compile(struct gs4_shader *s, unsigned in, unsigned out, int vout, PFN_CompileShader compile)
{
    char *t = gs_translate(s->src, in, out, vout);
    const GLchar *p = t ? t : s->src;
    GLint ok = 0;
    RF(ShaderSource, PFN_ShaderSource)(s->id, 1, &p, NULL);
    compile(s->id);
    s->in = in; s->out = out; s->vout = vout; s->compiled = 1;
    if (RF(GetShaderiv, PFN_GetShaderiv)) RF(GetShaderiv, PFN_GetShaderiv)(s->id, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char msg[2048] = "";
        if (RF(GetShaderInfoLog, PFN_GetInfoLog)) RF(GetShaderInfoLog, PFN_GetInfoLog)(s->id, sizeof msg, NULL, msg);
        log_msg("geometry_shader4: shader %u does not compile as GLSL 1.50:\n%s\n---- translated source ----\n%s\n----\n", s->id, msg, p);
    }
    free(t);
}

static GLuint APIENTRY gs4_create(GLenum type, int arb)
{
    GLuint id = arb ? RF(CreateShaderObjectARB, PFN_CreateShader)(type) : RF(CreateShader, PFN_CreateShader)(type);
    if (type == GL_GEOMETRY_SHADER && id && gs4_nsh < GS4_MAX) {
        struct gs4_shader *s = &gs4_sh[gs4_nsh++];
        memset(s, 0, sizeof *s);
        s->id = id;
    }
    return id;
}
static GLuint APIENTRY gs4_CreateShader(GLenum type) { return gs4_create(type, 0); }
static GLuint APIENTRY gs4_CreateShaderObjectARB(GLenum type) { return gs4_create(type, 1); }

static void gs4_source(GLuint id, int count, const GLchar *const *str, const GLint *len, int arb)
{
    struct gs4_shader *s = gs4_find_sh(id);
    size_t n = 0;
    int i;
    if (!s || count <= 0 || !str) {
        if (arb) RF(ShaderSourceARB, PFN_ShaderSource)(id, count, str, len);
        else RF(ShaderSource, PFN_ShaderSource)(id, count, str, len);
        return;
    }
    for (i = 0; i < count; ++i) n += (len && len[i] >= 0) ? (size_t)len[i] : strlen(str[i]);
    free(s->src);
    s->src = malloc(n + 1);
    n = 0;
    for (i = 0; i < count; ++i) {
        size_t k = (len && len[i] >= 0) ? (size_t)len[i] : strlen(str[i]);
        memcpy(s->src + n, str[i], k);
        n += k;
    }
    s->src[n] = 0;
    s->compiled = 0;   /* the source reaches the driver at compile time, translated */
}
static void APIENTRY gs4_ShaderSource(GLuint id, int count, const GLchar *const *str, const GLint *len) { gs4_source(id, count, str, len, 0); }
static void APIENTRY gs4_ShaderSourceARB(GLuint id, int count, const GLchar *const *str, const GLint *len) { gs4_source(id, count, str, len, 1); }

static void gs4_compile_call(GLuint id, int arb)
{
    PFN_CompileShader compile = arb ? RF(CompileShaderARB, PFN_CompileShader) : RF(CompileShader, PFN_CompileShader);
    struct gs4_shader *s = gs4_find_sh(id);
    if (!s || !s->src) { compile(id); return; }
    /* the layout is not known before glLinkProgram; compile with the EXT defaults (or the last ones) for the game's status check */
    gs4_compile(s, s->compiled ? s->in : GS_TRIANGLES, s->compiled ? s->out : GS_TRIANGLE_STRIP, s->compiled ? s->vout : 1, compile);
    ++gs4_compiles;
}
static void APIENTRY gs4_CompileShader(GLuint id) { gs4_compile_call(id, 0); }
static void APIENTRY gs4_CompileShaderARB(GLuint id) { gs4_compile_call(id, 1); }

static void gs4_attach_call(GLuint prog, GLuint sh, int arb)
{
    if (gs4_find_sh(sh) && gs4_nat < GS4_MAX) {
        gs4_at[gs4_nat].prog = prog; gs4_at[gs4_nat].sh = sh; ++gs4_nat;
    }
    if (arb) RF(AttachObjectARB, PFN_AttachShader)(prog, sh);
    else RF(AttachShader, PFN_AttachShader)(prog, sh);
}
static void APIENTRY gs4_AttachShader(GLuint prog, GLuint sh) { gs4_attach_call(prog, sh, 0); }
static void APIENTRY gs4_AttachObjectARB(GLuint prog, GLuint sh) { gs4_attach_call(prog, sh, 1); }

static void gs4_link_call(GLuint prog, int arb)
{
    struct gs4_prog *p = gs4_find_pr(prog, 0);
    int i, has_gs = 0;
    for (i = 0; i < gs4_nat; ++i) {
        struct gs4_shader *s;
        if (gs4_at[i].prog != prog || !(s = gs4_find_sh(gs4_at[i].sh)) || !s->src) continue;
        has_gs = 1;
        {
            unsigned in, out;
            int vout;
            if (p) {
                in = p->in; out = p->out; vout = p->vout > 0 ? p->vout : 1;
            } else {
                gs_guess_layout(s->src, &in, &out, &vout);
                if (gs4_guessed++ < 16)
                    log_msg("geometry_shader4: program %u: the game set no layout; from the shader: %s in, %s out, %d vertices\n",
                            prog, gs_in_name(in), gs_out_name(out), vout);
            }
            if (!s->compiled || s->in != in || s->out != out || s->vout != vout) {
                gs4_compile(s, in, out, vout, RF(CompileShader, PFN_CompileShader));
                ++gs4_recompiles;
            }
        }
    }
    if (arb) RF(LinkProgramARB, PFN_LinkProgram)(prog);
    else RF(LinkProgram, PFN_LinkProgram)(prog);
    if (has_gs && RF(GetProgramiv, PFN_GetProgramiv)) {
        GLint ok = 0;
        RF(GetProgramiv, PFN_GetProgramiv)(prog, GL_LINK_STATUS, &ok);
        if (ok) ++gs4_links_ok;
        else {
            char msg[2048] = "";
            ++gs4_links_failed;
            if (RF(GetProgramInfoLog, PFN_GetInfoLog)) RF(GetProgramInfoLog, PFN_GetInfoLog)(prog, sizeof msg, NULL, msg);
            log_msg("geometry_shader4: program %u with a geometry shader does not link:\n%s\n", prog, msg);
        }
    }
}
static void APIENTRY gs4_LinkProgram(GLuint prog) { gs4_link_call(prog, 0); }
static void APIENTRY gs4_LinkProgramARB(GLuint prog) { gs4_link_call(prog, 1); }

static void APIENTRY gs4_ProgramParameteri(GLuint prog, GLenum pname, GLint value)
{
    struct gs4_prog *p;
    if (pname != GL_GEOMETRY_VERTICES_OUT && pname != GL_GEOMETRY_INPUT_TYPE && pname != GL_GEOMETRY_OUTPUT_TYPE) {
        if (RF(ProgramParameteri, PFN_ProgramParameteri)) RF(ProgramParameteri, PFN_ProgramParameteri)(prog, pname, value);
        return;
    }
    p = gs4_find_pr(prog, 1);
    if (pname == GL_GEOMETRY_VERTICES_OUT) p->vout = value;
    else if (pname == GL_GEOMETRY_INPUT_TYPE) p->in = (unsigned)value;
    else p->out = (unsigned)value;
}

static void APIENTRY gs4_FramebufferTexture(GLenum target, GLenum att, GLuint tex, GLint level)
{
    if (RF(FramebufferTexture, PFN_FramebufferTexture)) RF(FramebufferTexture, PFN_FramebufferTexture)(target, att, tex, level);
}
static void APIENTRY gs4_FramebufferTextureLayer(GLenum target, GLenum att, GLuint tex, GLint level, GLint layer)
{
    if (RF(FramebufferTextureLayer, PFN_FramebufferTextureLayer)) RF(FramebufferTextureLayer, PFN_FramebufferTextureLayer)(target, att, tex, level, layer);
}
static void APIENTRY gs4_FramebufferTextureFace(GLenum target, GLenum att, GLuint tex, GLint level, GLenum face)
{
    /* a cube map's faces are its layers 0..5 for layered attachments */
    gs4_FramebufferTextureLayer(target, att, tex, level, (GLint)(face - GL_TEXTURE_CUBE_MAP_POSITIVE_X));
}

/* forget deleted shaders and programs, so the tables do not fill up over many level loads */
static void gs4_forget(GLuint id, int shader, int program)
{
    int i;
    for (i = 0; shader && i < gs4_nsh; ++i)
        if (gs4_sh[i].id == id) { free(gs4_sh[i].src); gs4_sh[i] = gs4_sh[--gs4_nsh]; break; }
    for (i = 0; program && i < gs4_npr; ++i)
        if (gs4_pr[i].id == id) { gs4_pr[i] = gs4_pr[--gs4_npr]; break; }
    for (i = 0; i < gs4_nat; )
        if ((shader && gs4_at[i].sh == id) || (program && gs4_at[i].prog == id)) gs4_at[i] = gs4_at[--gs4_nat];
        else ++i;
}
typedef void(APIENTRY *PFN_Delete)(GLuint);
typedef void(APIENTRY *PFN_Detach)(GLuint, GLuint);
static void APIENTRY gs4_DeleteShader(GLuint id) { gs4_forget(id, 1, 0); RF(DeleteShader, PFN_Delete)(id); }
static void APIENTRY gs4_DeleteProgram(GLuint id) { gs4_forget(id, 0, 1); RF(DeleteProgram, PFN_Delete)(id); }
static void APIENTRY gs4_DeleteObjectARB(GLuint id) { gs4_forget(id, 1, 1); RF(DeleteObjectARB, PFN_Delete)(id); }
static void gs4_detach(GLuint prog, GLuint sh)
{
    int i;
    for (i = 0; i < gs4_nat; ++i)
        if (gs4_at[i].prog == prog && gs4_at[i].sh == sh) { gs4_at[i] = gs4_at[--gs4_nat]; break; }
}
static void APIENTRY gs4_DetachShader(GLuint prog, GLuint sh) { gs4_detach(prog, sh); RF(DetachShader, PFN_Detach)(prog, sh); }
static void APIENTRY gs4_DetachObjectARB(GLuint prog, GLuint sh) { gs4_detach(prog, sh); RF(DetachObjectARB, PFN_Detach)(prog, sh); }

static const struct { const char *name; void *fn; } gs4_wrapped[] = {
    { "glDeleteShader", (void *)gs4_DeleteShader }, { "glDeleteProgram", (void *)gs4_DeleteProgram },
    { "glDeleteObjectARB", (void *)gs4_DeleteObjectARB },
    { "glDetachShader", (void *)gs4_DetachShader }, { "glDetachObjectARB", (void *)gs4_DetachObjectARB },
    { "glCreateShader", (void *)gs4_CreateShader }, { "glCreateShaderObjectARB", (void *)gs4_CreateShaderObjectARB },
    { "glShaderSource", (void *)gs4_ShaderSource }, { "glShaderSourceARB", (void *)gs4_ShaderSourceARB },
    { "glCompileShader", (void *)gs4_CompileShader }, { "glCompileShaderARB", (void *)gs4_CompileShaderARB },
    { "glAttachShader", (void *)gs4_AttachShader }, { "glAttachObjectARB", (void *)gs4_AttachObjectARB },
    { "glLinkProgram", (void *)gs4_LinkProgram }, { "glLinkProgramARB", (void *)gs4_LinkProgramARB },
    { "glProgramParameteriEXT", (void *)gs4_ProgramParameteri }, { "glProgramParameteriARB", (void *)gs4_ProgramParameteri },
    { "glFramebufferTextureEXT", (void *)gs4_FramebufferTexture }, { "glFramebufferTextureARB", (void *)gs4_FramebufferTexture },
    { "glFramebufferTextureLayerEXT", (void *)gs4_FramebufferTextureLayer }, { "glFramebufferTextureLayerARB", (void *)gs4_FramebufferTextureLayer },
    { "glFramebufferTextureFaceEXT", (void *)gs4_FramebufferTextureFace }, { "glFramebufferTextureFaceARB", (void *)gs4_FramebufferTextureFace },
};

const unsigned char *WINAPI glGetString_hook(GLenum name)
{
    if (name == GL_EXTENSIONS && gs4_on()) return (const unsigned char *)gs4_extensions;
    return REAL(glGetString, PFN_GetString)(name);
}

void *WINAPI wglGetProcAddress_hook(const char *name)
{
    size_t i;
    if (name && gs4_on())
        for (i = 0; i < sizeof gs4_wrapped / sizeof *gs4_wrapped; ++i)
            if (!strcmp(name, gs4_wrapped[i].name)) return gs4_wrapped[i].fn;
    return REAL(wglGetProcAddress, PFN_GetProcAddress)(name);
}

static void gs4_report(void)
{
    if (gs4_state > 0)
        log_msg("geometry_shader4: %lu geometry shaders compiled, %lu recompiled at link for their layout (%lu with the layout read from the shader); programs linked %lu, failed %lu\n",
                gs4_compiles, gs4_recompiles, gs4_guessed, gs4_links_ok, gs4_links_failed);
}
