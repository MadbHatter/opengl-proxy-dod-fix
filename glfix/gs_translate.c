/*
 * gs_translate.c: rewrites a GL_EXT_geometry_shader4 geometry shader as a
 * GLSL 1.50 compatibility-profile geometry shader.
 *
 * Mesa has core geometry shaders (OpenGL 3.2) but not the 2008 EXT/ARB
 * geometry_shader4 extensions, which Darkest of Days needs for its APEX smoke
 * and spark sprites. The two dialects differ only in how things are spelled,
 * not in what they compute:
 *
 *   EXT_geometry_shader4                 GLSL 1.50 compatibility
 *   #extension GL_EXT_geometry_shader4   (removed)
 *   glProgramParameteriEXT(prog,          layout(points) in;
 *     GEOMETRY_INPUT_TYPE, ...)           layout(triangle_strip, max_vertices = N) out;
 *   varying in  T x[];                    in  T x[];
 *   varying out T y;                      out T y;
 *   gl_PositionIn[i]                      gl_in[i].gl_Position
 *   gl_FrontColorIn[i] (and the others)   gl_in[i].gl_FrontColor
 *   gl_TexCoordIn[i][j]                   gl_in[i].gl_TexCoord[j]
 *   gl_VerticesIn                         gl_in.length()
 *
 * Outputs (gl_Position, gl_FrontColor, gl_TexCoord[], EmitVertex, EndPrimitive)
 * are the same in both. No Windows or GL headers: the same file is built into
 * the proxy and into the Linux test that compiles the result with Mesa.
 */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define GS_POINTS 0x0000
#define GS_LINES 0x0001
#define GS_LINE_STRIP 0x0003
#define GS_TRIANGLES 0x0004
#define GS_TRIANGLE_STRIP 0x0005
#define GS_LINES_ADJACENCY 0x000A
#define GS_TRIANGLES_ADJACENCY 0x000C

static const char *gs_in_name(unsigned t)
{
    switch (t) {
    case GS_POINTS: return "points";
    case GS_LINES: return "lines";
    case GS_LINES_ADJACENCY: return "lines_adjacency";
    case GS_TRIANGLES_ADJACENCY: return "triangles_adjacency";
    default: return "triangles";   /* GL_TRIANGLES, the EXT default */
    }
}

static const char *gs_out_name(unsigned t)
{
    switch (t) {
    case GS_POINTS: return "points";
    case GS_LINE_STRIP: return "line_strip";
    default: return "triangle_strip";   /* GL_TRIANGLE_STRIP, the EXT default */
    }
}

struct gs_buf { char *p; size_t n, cap; };

static void gs_put(struct gs_buf *b, const char *s, size_t n)
{
    if (b->n + n + 1 > b->cap) {
        size_t c = b->cap ? b->cap * 2 : 4096;
        while (c < b->n + n + 1) c *= 2;
        b->p = realloc(b->p, c);
        b->cap = c;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}
static void gs_puts(struct gs_buf *b, const char *s) { gs_put(b, s, strlen(s)); }

static int gs_ident(char c) { return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

/* s points at '['; returns the position after the matching ']' (or NULL). */
static const char *gs_bracket(const char *s)
{
    int depth = 0;
    for (; *s; ++s) {
        if (*s == '[') ++depth;
        else if (*s == ']' && --depth == 0) return s + 1;
    }
    return NULL;
}

/* per-vertex inputs: EXT name -> gl_PerVertex member */
static const struct { const char *ext, *member; } gs_inputs[] = {
    { "gl_PositionIn", "gl_Position" },
    { "gl_PointSizeIn", "gl_PointSize" },
    { "gl_ClipVertexIn", "gl_ClipVertex" },
    { "gl_FrontColorIn", "gl_FrontColor" },
    { "gl_BackColorIn", "gl_BackColor" },
    { "gl_FrontSecondaryColorIn", "gl_FrontSecondaryColor" },
    { "gl_BackSecondaryColorIn", "gl_BackSecondaryColor" },
    { "gl_TexCoordIn", "gl_TexCoord" },
    { "gl_FogFragCoordIn", "gl_FogFragCoord" },
};

/* Is the line starting at s a preprocessor line naming `word` (after '#')? */
static int gs_directive(const char *s, const char *word)
{
    while (*s == ' ' || *s == '\t') ++s;
    if (*s != '#') return 0;
    ++s;
    while (*s == ' ' || *s == '\t') ++s;
    return strncmp(s, word, strlen(word)) == 0 && !gs_ident(s[strlen(word)]);
}

/*
 * The layout when the program never gets one from glProgramParameteriEXT (Darkest of Days does not call it on Mesa):
 * points in if the shader only reads input vertex 0 (one sprite per particle), else triangles; a triangle strip out,
 * at most as many vertices as the shader has EmitVertex() calls outside comments (an upper bound: calls in code the
 * preprocessor drops count too, which only raises the limit). Right for shaders without loops around EmitVertex,
 * which is all the game has.
 */
void gs_guess_layout(const char *src, unsigned *in, unsigned *out, int *vout)
{
    const char *s = src;
    int emits = 0, only0 = 1;
    while (*s) {
        if (s[0] == '/' && s[1] == '/') { while (*s && *s != '\n') ++s; continue; }
        if (s[0] == '/' && s[1] == '*') { const char *e = strstr(s + 2, "*/"); s = e ? e + 2 : s + strlen(s); continue; }
        if (!strncmp(s, "EmitVertex", 10) && (s == src || !gs_ident(s[-1])) && !gs_ident(s[10])) { ++emits; s += 10; continue; }
        if (!strncmp(s, "In[", 3) && s > src && gs_ident(s[-1])) {   /* xxxIn[index]: is the index 0 or the constant i = 0? */
            const char *t = s + 3;
            while (*t == ' ') ++t;
            /* [] is a declaration; [0] and [i] (the game's "const int i = 0") read vertex 0 */
            if (t[0] != ']' && !((t[0] == '0' || t[0] == 'i') && (t[1] == ']' || t[1] == ' '))) only0 = 0;
        }
        if (!strncmp(s, "gl_VerticesIn", 13)) only0 = 0;
        ++s;
    }
    *in = only0 ? GS_POINTS : GS_TRIANGLES;
    *out = GS_TRIANGLE_STRIP;
    *vout = emits > 0 ? emits : 1;
}

/*
 * Returns a malloc'ed GLSL 1.50 source, or NULL if `src` is not an
 * EXT/ARB_geometry_shader4 shader (then the caller passes it on unchanged).
 * in_type/out_type/vertices_out are the program's glProgramParameteriEXT values.
 */
char *gs_translate(const char *src, unsigned in_type, unsigned out_type, int vertices_out)
{
    struct gs_buf b = { 0 };
    const char *s = src;
    char head[256];
    int line_start = 1;

    if (!strstr(src, "geometry_shader4") && !strstr(src, "gl_PositionIn") && !strstr(src, "EmitVertex"))
        return NULL;
    if (vertices_out <= 0) vertices_out = 1;

    snprintf(head, sizeof head, "#version 150 compatibility\nlayout(%s) in;\nlayout(%s, max_vertices = %d) out;\n",
             gs_in_name(in_type), gs_out_name(out_type), vertices_out);
    gs_puts(&b, head);
    /* the shader's own line 1 is now line 4: keep compiler messages pointing at the right line */
    gs_puts(&b, "#line 1\n");

    while (*s) {
        const char *eol = strchr(s, '\n'), *g4 = strstr(s, "geometry_shader4");
        if (!eol) eol = s + strlen(s);
        if (line_start && (gs_directive(s, "version") || (gs_directive(s, "extension") && g4 && g4 < eol))) {
            const char *e = *eol ? eol : NULL;
            gs_puts(&b, "//");   /* keep the line (and the numbering), commented out */
            if (!e) { gs_puts(&b, s); break; }
            gs_put(&b, s, (size_t)(e - s + 1));
            s = e + 1;
            continue;
        }
        line_start = 0;
        if (*s == '\n') { gs_put(&b, s, 1); ++s; line_start = 1; continue; }
        if (s[0] == '/' && s[1] == '/') {   /* line comment: copy as is */
            const char *e = strchr(s, '\n');
            if (!e) { gs_puts(&b, s); break; }
            gs_put(&b, s, (size_t)(e - s));
            s = e;
            continue;
        }
        if (s[0] == '/' && s[1] == '*') {   /* block comment */
            const char *e = strstr(s + 2, "*/");
            e = e ? e + 2 : s + strlen(s);
            gs_put(&b, s, (size_t)(e - s));
            s = e;
            continue;
        }
        if (gs_ident(*s) && (s == src || !gs_ident(s[-1]))) {
            const char *e = s;
            size_t n, k;
            while (gs_ident(*e)) ++e;
            n = (size_t)(e - s);
            if (n == 7 && !strncmp(s, "varying", 7)) {   /* "varying in" / "varying out" -> "in" / "out" */
                const char *t = e;
                while (*t == ' ' || *t == '\t') ++t;
                if ((!strncmp(t, "in", 2) && !gs_ident(t[2])) || (!strncmp(t, "out", 3) && !gs_ident(t[3]))) {
                    s = t;
                    continue;
                }
            }
            if (n == 13 && !strncmp(s, "gl_VerticesIn", 13)) {
                gs_puts(&b, "gl_in.length()");
                s = e;
                continue;
            }
            for (k = 0; k < sizeof gs_inputs / sizeof *gs_inputs; ++k) {
                if (n == strlen(gs_inputs[k].ext) && !strncmp(s, gs_inputs[k].ext, n)) {
                    const char *t = e, *close;
                    while (*t == ' ' || *t == '\t') ++t;
                    if (*t != '[' || !(close = gs_bracket(t))) break;
                    gs_puts(&b, "gl_in");
                    gs_put(&b, t, (size_t)(close - t));   /* [index] */
                    gs_puts(&b, ".");
                    gs_puts(&b, gs_inputs[k].member);
                    s = close;
                    goto next;
                }
            }
            gs_put(&b, s, n);
            s = e;
            continue;
        }
        gs_put(&b, s, 1);
        ++s;
    next:;
    }
    return b.p;
}
