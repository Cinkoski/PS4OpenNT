/*
 * PROJECT:     LiberNT Sony PS4 OpenGL ICD
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     GLSL 1.10-3.30 Preprocessor, Lexer, and Recursive-Descent Parser.
 */

#include "glsl_gcn_priv.h"
#include <setjmp.h>

/* ============================================================================
 * Arena Allocator
 * ============================================================================ */

#define ARENA_CHUNK_SIZE 65536u
#define GLSL_MAX_ARRAY_LEN 4096

static void *
glsl_arena_alloc(GLSL_ARENA *a, size_t sz)
{
    size_t aligned = (sz + 7u) & ~(size_t)7u;
    if (aligned == 0u)
        aligned = 8u;
    if (!a->head || a->head->used + aligned > a->head->cap)
    {
        size_t cap = aligned > ARENA_CHUNK_SIZE ? aligned : ARENA_CHUNK_SIZE;
        GLSL_ARENA_CHUNK *ch = (GLSL_ARENA_CHUNK *)malloc(sizeof(GLSL_ARENA_CHUNK) + cap);
        if (!ch)
            return NULL;
        ch->next = a->head;
        ch->used = 0u;
        ch->cap = cap;
        a->head = ch;
    }
    void *ptr = a->head->data + a->head->used;
    a->head->used += aligned;
    memset(ptr, 0, aligned);
    return ptr;
}

void
glsl_arena_free(GLSL_ARENA *a)
{
    GLSL_ARENA_CHUNK *ch = a->head;
    while (ch)
    {
        GLSL_ARENA_CHUNK *nxt = ch->next;
        free(ch);
        ch = nxt;
    }
    a->head = NULL;
}

uint32_t
glsl_type_slots(const GLSL_PARSE_UNIT *u, const GLSL_TYPE *t)
{
    uint32_t elem = 0u;
    if (t->base == GLSL_BT_VOID || t->base == GLSL_BT_SAMPLER)
        return 0u;
    if (t->base == GLSL_BT_STRUCT)
    {
        if (u && t->struct_idx >= 0 && (uint32_t)t->struct_idx < u->struct_count)
        {
            const GLSL_STRUCT_DEF *sd = &u->structs[t->struct_idx];
            for (uint32_t i = 0; i < sd->field_count; i++)
                elem += glsl_type_slots(u, &sd->fields[i].type);
        }
    }
    else
    {
        elem = (uint32_t)(t->rows ? t->rows : 1u) * (uint32_t)(t->cols ? t->cols : 1u);
    }
    if (t->array_len > 0u)
        elem *= (uint32_t)t->array_len;
    return elem;
}

uint32_t
glsl_type_to_gl_enum(const GLSL_TYPE *t)
{
    if (t->base == GLSL_BT_SAMPLER)
    {
        switch (t->sampler_dim)
        {
            case GLSL_SAMPLER_1D:        return 0x8B5Du; /* GL_SAMPLER_1D */
            case GLSL_SAMPLER_2D_RECT:   return 0x8B63u; /* GL_SAMPLER_2D_RECT */
            case GLSL_SAMPLER_CUBE:      return 0x8B60u; /* GL_SAMPLER_CUBE */
            case GLSL_SAMPLER_3D:        return 0x8B5Fu; /* GL_SAMPLER_3D */
            case GLSL_SAMPLER_2D_ARRAY:  return 0x8DC1u; /* GL_SAMPLER_2D_ARRAY */
            case GLSL_SAMPLER_1D_ARRAY:  return 0x8DC0u; /* GL_SAMPLER_1D_ARRAY */
            case GLSL_SAMPLER_2D_SHADOW: return 0x8B62u; /* GL_SAMPLER_2D_SHADOW */
            case GLSL_SAMPLER_BUFFER:    return 0x8DC2u; /* GL_SAMPLER_BUFFER */
            case GLSL_SAMPLER_BUFFER_INT: return 0x8DD0u; /* GL_INT_SAMPLER_BUFFER */
            case GLSL_SAMPLER_BUFFER_UINT: return 0x8DD8u; /* GL_UNSIGNED_INT_SAMPLER_BUFFER */
            default:                     return 0x8B5Eu; /* GL_SAMPLER_2D */
        }
    }
    if (t->base == GLSL_BT_FLOAT)
    {
        if (t->cols == 1u)
        {
            if (t->rows == 1u) return 0x1406u; /* GL_FLOAT */
            if (t->rows == 2u) return 0x8B50u; /* GL_FLOAT_VEC2 */
            if (t->rows == 3u) return 0x8B51u; /* GL_FLOAT_VEC3 */
            return 0x8B52u;                    /* GL_FLOAT_VEC4 */
        }
        if (t->cols == 2u && t->rows == 2u) return 0x8B5Au; /* GL_FLOAT_MAT2 */
        if (t->cols == 3u && t->rows == 3u) return 0x8B5Bu; /* GL_FLOAT_MAT3 */
        if (t->cols == 4u && t->rows == 4u) return 0x8B5Cu; /* GL_FLOAT_MAT4 */
        if (t->cols == 2u && t->rows == 3u) return 0x8B65u; /* GL_FLOAT_MAT2x3 */
        if (t->cols == 2u && t->rows == 4u) return 0x8B66u; /* GL_FLOAT_MAT2x4 */
        if (t->cols == 3u && t->rows == 2u) return 0x8B67u; /* GL_FLOAT_MAT3x2 */
        if (t->cols == 3u && t->rows == 4u) return 0x8B68u; /* GL_FLOAT_MAT3x4 */
        if (t->cols == 4u && t->rows == 2u) return 0x8B69u; /* GL_FLOAT_MAT4x2 */
        if (t->cols == 4u && t->rows == 3u) return 0x8B6Au; /* GL_FLOAT_MAT4x3 */
        return 0x8B5Cu;
    }
    if (t->base == GLSL_BT_INT)
    {
        if (t->rows == 1u) return 0x1404u; /* GL_INT */
        if (t->rows == 2u) return 0x8B53u;
        if (t->rows == 3u) return 0x8B54u;
        return 0x8B55u;
    }
    if (t->base == GLSL_BT_UINT)
    {
        if (t->rows == 1u) return 0x1405u; /* GL_UNSIGNED_INT */
        if (t->rows == 2u) return 0x8DC6u;
        if (t->rows == 3u) return 0x8DC7u;
        return 0x8DC8u;
    }
    if (t->base == GLSL_BT_BOOL)
    {
        if (t->rows == 1u) return 0x8B56u; /* GL_BOOL */
        if (t->rows == 2u) return 0x8B57u;
        if (t->rows == 3u) return 0x8B58u;
        return 0x8B59u;
    }
    return 0x1406u;
}

/* ============================================================================
 * Dynamic String Builder (for Preprocessor)
 * ============================================================================ */

typedef struct _STRBUF
{
    char  *data;
    size_t len;
    size_t cap;
} STRBUF;

static void
sb_push_n(STRBUF *sb, const char *s, size_t n)
{
    if (sb->len + n + 1u > sb->cap)
    {
        size_t ncap = sb->cap ? sb->cap * 2u : 4096u;
        while (ncap < sb->len + n + 1u)
            ncap *= 2u;
        char *nb = (char *)realloc(sb->data, ncap);
        if (!nb)
            return;
        sb->data = nb;
        sb->cap = ncap;
    }
    if (n > 0u)
    {
        memcpy(sb->data + sb->len, s, n);
        sb->len += n;
    }
    sb->data[sb->len] = '\0';
}

static void
sb_push_ch(STRBUF *sb, char c)
{
    sb_push_n(sb, &c, 1u);
}

/* ============================================================================
 * Preprocessor (#version, #define obj/func, #undef, #ifdef/#ifndef/#if/#else/#endif)
 * ============================================================================ */

#define PP_MAX_MACROS   256u
#define PP_MAX_PARAMS   16u
#define PP_MAX_IF_DEPTH 32u

typedef struct _PP_MACRO
{
    char     name[64];
    int      is_func;
    uint32_t param_count;
    char     params[PP_MAX_PARAMS][32];
    char    *body;
} PP_MACRO;

typedef struct _PP_STATE
{
    PP_MACRO macros[PP_MAX_MACROS];
    uint32_t macro_count;
    int      version;
    int      if_stack[PP_MAX_IF_DEPTH];    /* 1=active, 0=skipping */
    int      if_taken[PP_MAX_IF_DEPTH];    /* 1=some branch already taken */
    uint32_t if_depth;
} PP_STATE;

static int
pp_is_active(const PP_STATE *pp)
{
    for (uint32_t i = 0; i < pp->if_depth; i++)
    {
        if (!pp->if_stack[i])
            return 0;
    }
    return 1;
}

static int
pp_find_macro(const PP_STATE *pp, const char *name, size_t len)
{
    for (uint32_t i = 0; i < pp->macro_count; i++)
    {
        if (strlen(pp->macros[i].name) == len && memcmp(pp->macros[i].name, name, len) == 0)
            return (int)i;
    }
    return -1;
}

static void
pp_define(PP_STATE *pp, const char *name, int is_func, uint32_t pcnt,
          char params[PP_MAX_PARAMS][32], const char *body)
{
    int idx = pp_find_macro(pp, name, strlen(name));
    PP_MACRO *m;
    if (idx >= 0)
    {
        m = &pp->macros[idx];
        free(m->body);
    }
    else
    {
        if (pp->macro_count >= PP_MAX_MACROS)
            return;
        m = &pp->macros[pp->macro_count++];
        memset(m, 0, sizeof(*m));
        snprintf(m->name, sizeof(m->name), "%s", name);
    }
    m->is_func = is_func;
    m->param_count = pcnt;
    for (uint32_t i = 0; i < pcnt && i < PP_MAX_PARAMS; i++)
        snprintf(m->params[i], sizeof(m->params[i]), "%s", params[i]);
    size_t blen = strlen(body);
    m->body = (char *)malloc(blen + 1u);
    if (m->body)
        memcpy(m->body, body, blen + 1u);
}

static void
pp_undef(PP_STATE *pp, const char *name)
{
    int idx = pp_find_macro(pp, name, strlen(name));
    if (idx < 0)
        return;
    free(pp->macros[idx].body);
    for (uint32_t i = (uint32_t)idx; i + 1u < pp->macro_count; i++)
        pp->macros[i] = pp->macros[i + 1u];
    pp->macro_count--;
}

static int is_ident_start(char c) { return isalpha((unsigned char)c) || c == '_'; }
static int is_ident_char(char c)  { return isalnum((unsigned char)c) || c == '_'; }

static const char *
pp_read_macro_params(const char *p, char params[PP_MAX_PARAMS][32], uint32_t *count)
{
    while (*p == ' ' || *p == '\t') p++;
    if (*p == ')')
        return p + 1;

    for (;;)
    {
        const char *start = p;
        if (!is_ident_start(*p) || *count >= PP_MAX_PARAMS)
            return NULL;
        do p++; while (is_ident_char(*p));
        size_t len = (size_t)(p - start);
        if (len >= sizeof(params[0]))
            return NULL;
        memcpy(params[*count], start, len);
        params[*count][len] = '\0';
        ++*count;

        while (*p == ' ' || *p == '\t') p++;
        if (*p == ')')
            return p + 1;
        if (*p != ',')
            return NULL;
        p++;
        while (*p == ' ' || *p == '\t') p++;
    }
}

static void pp_expand_text(const PP_STATE *pp, const char *src, size_t len, STRBUF *out, int depth);

static void
pp_expand_text(const PP_STATE *pp, const char *src, size_t len, STRBUF *out, int depth)
{
    size_t i = 0;
    if (depth > 16)
    {
        sb_push_n(out, src, len);
        return;
    }
    while (i < len)
    {
        if (is_ident_start(src[i]))
        {
            size_t start = i++;
            while (i < len && is_ident_char(src[i]))
                i++;
            size_t idlen = i - start;
            int midx = pp_find_macro(pp, src + start, idlen);
            if (midx >= 0)
            {
                const PP_MACRO *m = &pp->macros[midx];
                if (!m->is_func)
                {
                    if (m->body && m->body[0])
                        pp_expand_text(pp, m->body, strlen(m->body), out, depth + 1);
                    continue;
                }
                /* Function-like macro: check for '(' */
                size_t j = i;
                while (j < len && (src[j] == ' ' || src[j] == '\t'))
                    j++;
                if (j < len && src[j] == '(')
                {
                    j++;
                    char *args[PP_MAX_PARAMS];
                    uint32_t argc = 0;
                    int paren = 1;
                    size_t arg_start = j;
                    while (j < len && paren > 0)
                    {
                        if (src[j] == '(') paren++;
                        else if (src[j] == ')')
                        {
                            paren--;
                            if (paren == 0)
                            {
                                if (argc < PP_MAX_PARAMS && (argc > 0 || j > arg_start || m->param_count > 0))
                                {
                                    STRBUF ab = {0};
                                    pp_expand_text(pp, src + arg_start, j - arg_start, &ab, depth + 1);
                                    args[argc++] = ab.data ? ab.data : calloc(1, 1);
                                }
                                j++;
                                break;
                            }
                        }
                        else if (src[j] == ',' && paren == 1)
                        {
                            if (argc < PP_MAX_PARAMS)
                            {
                                STRBUF ab = {0};
                                pp_expand_text(pp, src + arg_start, j - arg_start, &ab, depth + 1);
                                args[argc++] = ab.data ? ab.data : calloc(1, 1);
                            }
                            arg_start = j + 1;
                        }
                        j++;
                    }
                    /* Substitute parameters into body */
                    STRBUF subst = {0};
                    const char *b = m->body ? m->body : "";
                    size_t blen = strlen(b), k = 0;
                    while (k < blen)
                    {
                        if (is_ident_start(b[k]))
                        {
                            size_t bs = k++;
                            while (k < blen && is_ident_char(b[k])) k++;
                            int matched = -1;
                            for (uint32_t p = 0; p < m->param_count && p < argc; p++)
                            {
                                if (strlen(m->params[p]) == k - bs &&
                                    memcmp(m->params[p], b + bs, k - bs) == 0)
                                {
                                    matched = (int)p;
                                    break;
                                }
                            }
                            if (matched >= 0)
                                sb_push_n(&subst, args[matched], strlen(args[matched]));
                            else
                                sb_push_n(&subst, b + bs, k - bs);
                        }
                        else
                        {
                            sb_push_ch(&subst, b[k++]);
                        }
                    }
                    if (subst.data)
                    {
                        pp_expand_text(pp, subst.data, subst.len, out, depth + 1);
                        free(subst.data);
                    }
                    for (uint32_t p = 0; p < argc; p++)
                        free(args[p]);
                    i = j;
                    continue;
                }
            }
            sb_push_n(out, src + start, idlen);
        }
        else
        {
            sb_push_ch(out, src[i++]);
        }
    }
}

/* Constant integer expression evaluator for #if / #elif */
typedef struct _PP_EXPR
{
    const char *p;
} PP_EXPR;

static void pp_skip_ws(PP_EXPR *e) { while (*e->p == ' ' || *e->p == '\t') e->p++; }
static int64_t pp_eval_lor(PP_EXPR *e);

static int64_t
pp_eval_primary(PP_EXPR *e)
{
    pp_skip_ws(e);
    if (*e->p == '(')
    {
        e->p++;
        int64_t v = pp_eval_lor(e);
        pp_skip_ws(e);
        if (*e->p == ')') e->p++;
        return v;
    }
    if (*e->p == '!') { e->p++; return !pp_eval_primary(e); }
    if (*e->p == '~') { e->p++; return ~pp_eval_primary(e); }
    if (*e->p == '-') { e->p++; return -pp_eval_primary(e); }
    if (*e->p == '+') { e->p++; return pp_eval_primary(e); }
    if (isdigit((unsigned char)*e->p))
    {
        char *end = NULL;
        int64_t v = (int64_t)strtoll(e->p, &end, 0);
        e->p = end;
        while (*e->p == 'u' || *e->p == 'U' || *e->p == 'l' || *e->p == 'L') e->p++;
        return v;
    }
    if (is_ident_start(*e->p))
    {
        while (is_ident_char(*e->p)) e->p++;
        return 0; /* undefined identifier evaluates to 0 in C/GLSL #if */
    }
    return 0;
}

static int64_t pp_eval_mul(PP_EXPR *e)
{
    int64_t v = pp_eval_primary(e);
    for (;;)
    {
        pp_skip_ws(e);
        if (*e->p == '*') { e->p++; v *= pp_eval_primary(e); }
        else if (*e->p == '/') { e->p++; int64_t r = pp_eval_primary(e); v = r ? v / r : 0; }
        else if (*e->p == '%') { e->p++; int64_t r = pp_eval_primary(e); v = r ? v % r : 0; }
        else break;
    }
    return v;
}

static int64_t pp_eval_add(PP_EXPR *e)
{
    int64_t v = pp_eval_mul(e);
    for (;;)
    {
        pp_skip_ws(e);
        if (*e->p == '+') { e->p++; v += pp_eval_mul(e); }
        else if (*e->p == '-') { e->p++; v -= pp_eval_mul(e); }
        else break;
    }
    return v;
}

static int64_t pp_eval_rel(PP_EXPR *e)
{
    int64_t v = pp_eval_add(e);
    for (;;)
    {
        pp_skip_ws(e);
        if (e->p[0] == '<' && e->p[1] == '=') { e->p += 2; v = (v <= pp_eval_add(e)); }
        else if (e->p[0] == '>' && e->p[1] == '=') { e->p += 2; v = (v >= pp_eval_add(e)); }
        else if (e->p[0] == '<' && e->p[1] != '<') { e->p++; v = (v < pp_eval_add(e)); }
        else if (e->p[0] == '>' && e->p[1] != '>') { e->p++; v = (v > pp_eval_add(e)); }
        else break;
    }
    return v;
}

static int64_t pp_eval_eq(PP_EXPR *e)
{
    int64_t v = pp_eval_rel(e);
    for (;;)
    {
        pp_skip_ws(e);
        if (e->p[0] == '=' && e->p[1] == '=') { e->p += 2; v = (v == pp_eval_rel(e)); }
        else if (e->p[0] == '!' && e->p[1] == '=') { e->p += 2; v = (v != pp_eval_rel(e)); }
        else break;
    }
    return v;
}

static int64_t pp_eval_band(PP_EXPR *e)
{
    int64_t v = pp_eval_eq(e);
    for (;;)
    {
        pp_skip_ws(e);
        if (e->p[0] != '&' || e->p[1] == '&') return v;
        e->p++;
        v &= pp_eval_eq(e);
    }
}

static int64_t pp_eval_bxor(PP_EXPR *e)
{
    int64_t v = pp_eval_band(e);
    for (;;)
    {
        pp_skip_ws(e);
        if (*e->p != '^') return v;
        e->p++;
        v ^= pp_eval_band(e);
    }
}

static int64_t pp_eval_bor(PP_EXPR *e)
{
    int64_t v = pp_eval_bxor(e);
    for (;;)
    {
        pp_skip_ws(e);
        if (e->p[0] != '|' || e->p[1] == '|') return v;
        e->p++;
        v |= pp_eval_bxor(e);
    }
}

static int64_t pp_eval_land(PP_EXPR *e)
{
    int64_t v = pp_eval_bor(e);
    for (;;)
    {
        pp_skip_ws(e);
        if (e->p[0] == '&' && e->p[1] == '&') { e->p += 2; int64_t r = pp_eval_bor(e); v = (v && r); }
        else break;
    }
    return v;
}

static int64_t pp_eval_lor(PP_EXPR *e)
{
    int64_t v = pp_eval_land(e);
    for (;;)
    {
        pp_skip_ws(e);
        if (e->p[0] == '|' && e->p[1] == '|') { e->p += 2; int64_t r = pp_eval_land(e); v = (v || r); }
        else break;
    }
    return v;
}

static int64_t
pp_eval_if_expr(const PP_STATE *pp, const char *expr)
{
    /* First resolve defined(X) / defined X before macro expansion */
    STRBUF pre = {0};
    const char *p = expr;
    while (*p)
    {
        if ((p == expr || !is_ident_char(p[-1])) &&
            strncmp(p, "defined", 7) == 0 && !is_ident_char(p[7]))
        {
            p += 7;
            while (*p == ' ' || *p == '\t') p++;
            int paren = 0;
            if (*p == '(') { paren = 1; p++; while (*p == ' ' || *p == '\t') p++; }
            const char *s = p;
            while (is_ident_char(*p)) p++;
            int found = (pp_find_macro(pp, s, (size_t)(p - s)) >= 0);
            if (paren) { while (*p == ' ' || *p == '\t') p++; if (*p == ')') p++; }
            sb_push_ch(&pre, found ? '1' : '0');
        }
        else
        {
            sb_push_ch(&pre, *p++);
        }
    }
    STRBUF exp = {0};
    if (pre.data)
    {
        pp_expand_text(pp, pre.data, pre.len, &exp, 0);
        free(pre.data);
    }
    PP_EXPR pe;
    pe.p = exp.data ? exp.data : "";
    int64_t res = pp_eval_lor(&pe);
    free(exp.data);
    return res;
}

static char *
pp_run(const char *raw_src, GLSL_PARSE_UNIT *unit)
{
    /* Step 1: Strip comments while preserving newlines & handle backslash-newline splicing */
    STRBUF clean = {0};
    const char *p = raw_src;
    while (*p)
    {
        if (p[0] == '\\' && p[1] == '\n') { p += 2; continue; }
        if (p[0] == '\\' && p[1] == '\r' && p[2] == '\n') { p += 3; continue; }
        if (p[0] == '/' && p[1] == '/')
        {
            p += 2;
            while (*p && *p != '\n') p++;
            continue;
        }
        if (p[0] == '/' && p[1] == '*')
        {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/'))
            {
                if (*p == '\n') sb_push_ch(&clean, '\n');
                p++;
            }
            if (p[0] == '*' && p[1] == '/') p += 2;
            sb_push_ch(&clean, ' ');
            continue;
        }
        if (*p == '\r') { p++; continue; }
        sb_push_ch(&clean, *p++);
    }

    PP_STATE pp;
    memset(&pp, 0, sizeof(pp));
    pp.version = 120;
    /* Standard GLSL predefined macros */
    char empty_params[PP_MAX_PARAMS][32];
    memset(empty_params, 0, sizeof(empty_params));
    pp_define(&pp, "__VERSION__", 0, 0, empty_params, "330");
    pp_define(&pp, "GL_core_profile", 0, 0, empty_params, "1");
    pp_define(&pp, "GL_compatibility_profile", 0, 0, empty_params, "1");

    STRBUF out = {0};
    const char *line = clean.data ? clean.data : "";
    uint32_t line_number = 1u;
    while (*line)
    {
        const char *nl = strchr(line, '\n');
        size_t llen = nl ? (size_t)(nl - line) : strlen(line);
        const char *s = line;
        while ((size_t)(s - line) < llen && (*s == ' ' || *s == '\t')) s++;

        if ((size_t)(s - line) < llen && *s == '#')
        {
            s++;
            while ((size_t)(s - line) < llen && (*s == ' ' || *s == '\t')) s++;
            const char *dir = s;
            while ((size_t)(s - line) < llen && is_ident_char(*s)) s++;
            size_t dlen = (size_t)(s - dir);
            while ((size_t)(s - line) < llen && (*s == ' ' || *s == '\t')) s++;
            size_t rlen = llen - (size_t)(s - line);
            char *rest = (char *)malloc(rlen + 1u);
            if (rest)
            {
                memcpy(rest, s, rlen);
                rest[rlen] = '\0';
            }

            if (dlen == 5 && memcmp(dir, "ifdef", 5) == 0)
            {
                char mname[64] = {0};
                size_t k = 0;
                while (rest && is_ident_char(rest[k]) && k + 1 < sizeof(mname)) { mname[k] = rest[k]; k++; }
                int cond = (pp_find_macro(&pp, mname, k) >= 0);
                if (pp.if_depth < PP_MAX_IF_DEPTH)
                {
                    pp.if_stack[pp.if_depth] = cond;
                    pp.if_taken[pp.if_depth] = cond;
                    pp.if_depth++;
                }
            }
            else if (dlen == 6 && memcmp(dir, "ifndef", 6) == 0)
            {
                char mname[64] = {0};
                size_t k = 0;
                while (rest && is_ident_char(rest[k]) && k + 1 < sizeof(mname)) { mname[k] = rest[k]; k++; }
                int cond = (pp_find_macro(&pp, mname, k) < 0);
                if (pp.if_depth < PP_MAX_IF_DEPTH)
                {
                    pp.if_stack[pp.if_depth] = cond;
                    pp.if_taken[pp.if_depth] = cond;
                    pp.if_depth++;
                }
            }
            else if (dlen == 2 && memcmp(dir, "if", 2) == 0)
            {
                int cond = (pp_is_active(&pp) && rest && pp_eval_if_expr(&pp, rest) != 0);
                if (pp.if_depth < PP_MAX_IF_DEPTH)
                {
                    pp.if_stack[pp.if_depth] = cond;
                    pp.if_taken[pp.if_depth] = cond;
                    pp.if_depth++;
                }
            }
            else if (dlen == 4 && memcmp(dir, "elif", 4) == 0)
            {
                if (pp.if_depth > 0)
                {
                    uint32_t top = pp.if_depth - 1u;
                    if (pp.if_taken[top])
                        pp.if_stack[top] = 0;
                    else
                    {
                        pp.if_stack[top] = 1;
                        int cond = (pp_is_active(&pp) && rest && pp_eval_if_expr(&pp, rest) != 0);
                        pp.if_stack[top] = cond;
                        pp.if_taken[top] = cond;
                    }
                }
            }
            else if (dlen == 4 && memcmp(dir, "else", 4) == 0)
            {
                if (pp.if_depth > 0)
                {
                    uint32_t top = pp.if_depth - 1u;
                    pp.if_stack[top] = !pp.if_taken[top];
                    pp.if_taken[top] = 1;
                }
            }
            else if (dlen == 5 && memcmp(dir, "endif", 5) == 0)
            {
                if (pp.if_depth > 0)
                    pp.if_depth--;
            }
            else if (pp_is_active(&pp))
            {
                if (dlen == 7 && memcmp(dir, "version", 7) == 0 && rest)
                {
                    pp.version = atoi(rest);
                    char vbuf[16];
                    snprintf(vbuf, sizeof(vbuf), "%d", pp.version);
                    pp_define(&pp, "__VERSION__", 0, 0, empty_params, vbuf);
                }
                else if (dlen == 6 && memcmp(dir, "define", 6) == 0 && rest)
                {
                    const char *q = rest;
                    char mname[64] = {0};
                    size_t k = 0;
                    while (is_ident_char(*q) && k + 1 < sizeof(mname)) mname[k++] = *q++;
                    int is_func = 0;
                    uint32_t pcnt = 0;
                    char params[PP_MAX_PARAMS][32];
                    memset(params, 0, sizeof(params));
                    if (*q == '(')
                    {
                        is_func = 1;
                        q = pp_read_macro_params(q + 1, params, &pcnt);
                        if (!q)
                        {
                            unit->failed = 1;
                            snprintf(unit->error, sizeof(unit->error), "GLSL line %u: invalid macro parameter list",
                                     line_number);
                        }
                    }
                    if (q && mname[0])
                    {
                        while (*q == ' ' || *q == '\t') q++;
                        pp_define(&pp, mname, is_func, pcnt, params, q);
                    }
                }
                else if (dlen == 5 && memcmp(dir, "undef", 5) == 0 && rest)
                {
                    char mname[64] = {0};
                    size_t k = 0;
                    while (is_ident_char(rest[k]) && k + 1 < sizeof(mname)) { mname[k] = rest[k]; k++; }
                    if (mname[0]) pp_undef(&pp, mname);
                }
                else if (dlen == 5 && memcmp(dir, "error", 5) == 0)
                {
                    unit->failed = 1;
                    snprintf(unit->error, sizeof(unit->error), "GLSL line %u: #error %.*s",
                             line_number, (int)(rlen < sizeof(unit->error) ? rlen : sizeof(unit->error)), s);
                }
            }
            free(rest);
            if (unit->failed)
                break;
            sb_push_ch(&out, '\n');
        }
        else if (pp_is_active(&pp))
        {
            pp_expand_text(&pp, line, llen, &out, 0);
            sb_push_ch(&out, '\n');
        }
        else
        {
            sb_push_ch(&out, '\n');
        }

        if (!nl) break;
        line = nl + 1;
        line_number++;
    }

    for (uint32_t i = 0; i < pp.macro_count; i++)
        free(pp.macros[i].body);
    free(clean.data);
    unit->version = pp.version;
    if (unit->failed)
    {
        free(out.data);
        return NULL;
    }
    return out.data ? out.data : (char *)calloc(1, 1);
}

/* ============================================================================
 * Lexer
 * ============================================================================ */

typedef enum _TOK_KIND
{
    TOK_EOF = 0,
    TOK_IDENT,
    TOK_INT,
    TOK_UINT,
    TOK_FLOAT,
    /* Punctuation */
    TOK_LPAREN, TOK_RPAREN, TOK_LBRACE, TOK_RBRACE, TOK_LBRACKET, TOK_RBRACKET,
    TOK_SEMI, TOK_COMMA, TOK_DOT, TOK_QUESTION, TOK_COLON,
    /* Operators */
    TOK_PLUS, TOK_MINUS, TOK_STAR, TOK_SLASH, TOK_PERCENT,
    TOK_TILDE, TOK_BANG, TOK_AMP, TOK_PIPE, TOK_CARET,
    TOK_EQ, TOK_NE, TOK_LT, TOK_LE, TOK_GT, TOK_GE,
    TOK_LAND, TOK_LOR, TOK_LXOR, TOK_SHL, TOK_SHR,
    TOK_ASSIGN, TOK_ADD_ASSIGN, TOK_SUB_ASSIGN, TOK_MUL_ASSIGN, TOK_DIV_ASSIGN, TOK_MOD_ASSIGN,
    TOK_BAND_ASSIGN, TOK_BOR_ASSIGN, TOK_BXOR_ASSIGN, TOK_SHL_ASSIGN, TOK_SHR_ASSIGN,
    TOK_INC, TOK_DEC,
    /* Keywords */
    TOK_KW_TRUE, TOK_KW_FALSE,
    TOK_KW_IF, TOK_KW_ELSE, TOK_KW_FOR, TOK_KW_WHILE, TOK_KW_DO,
    TOK_KW_SWITCH, TOK_KW_CASE, TOK_KW_DEFAULT,
    TOK_KW_BREAK, TOK_KW_CONTINUE, TOK_KW_RETURN, TOK_KW_DISCARD,
    TOK_KW_STRUCT,
    TOK_KW_CONST, TOK_KW_UNIFORM, TOK_KW_IN, TOK_KW_OUT, TOK_KW_INOUT,
    TOK_KW_ATTRIBUTE, TOK_KW_VARYING,
    TOK_KW_FLAT, TOK_KW_SMOOTH, TOK_KW_NOPERSP, TOK_KW_CENTROID, TOK_KW_INVARIANT,
    TOK_KW_LAYOUT, TOK_KW_PRECISION, TOK_KW_HIGHP, TOK_KW_MEDIUMP, TOK_KW_LOWP
} TOK_KIND;

typedef struct _TOKEN
{
    TOK_KIND    kind;
    const char *text;
    size_t      len;
    uint32_t    line;
    float       fval;
    int32_t     ival;
    uint32_t    uval;
} TOKEN;

typedef struct _PARSER
{
    GLSL_ARENA      *arena;
    GLSL_PARSE_UNIT *unit;
    const char      *src;
    const char      *cur;
    uint32_t         line;
    TOKEN            tok;
    TOKEN            peek;
    int              has_peek;
    int              is_fragment;
    int              function_returns_value;
    unsigned         loop_depth;
    unsigned         switch_depth;
    jmp_buf          allocation_failed;
} PARSER;

static void
parse_err(PARSER *p, const char *fmt, ...)
{
    va_list ap;
    if (p->unit->failed)
        return;
    p->unit->failed = 1;
    char msg[200];
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    snprintf(p->unit->error, sizeof(p->unit->error), "GLSL line %u: %s", p->tok.line, msg);
}

static void *
parse_alloc(PARSER *p, size_t size)
{
    void *ptr = glsl_arena_alloc(p->arena, size);
    if (!ptr)
    {
        parse_err(p, "out of memory");
        longjmp(p->allocation_failed, 1);
    }
    return ptr;
}

static char *
parse_strdup(PARSER *p, const char *s, size_t len)
{
    char *copy = (char *)parse_alloc(p, len + 1u);
    memcpy(copy, s, len);
    copy[len] = '\0';
    return copy;
}

static TOK_KIND
kw_lookup(const char *s, size_t n)
{
#define KW(str, tk) if (n == sizeof(str) - 1 && memcmp(s, str, n) == 0) return tk
    KW("true", TOK_KW_TRUE);
    KW("false", TOK_KW_FALSE);
    KW("if", TOK_KW_IF);
    KW("else", TOK_KW_ELSE);
    KW("for", TOK_KW_FOR);
    KW("while", TOK_KW_WHILE);
    KW("do", TOK_KW_DO);
    KW("switch", TOK_KW_SWITCH);
    KW("case", TOK_KW_CASE);
    KW("default", TOK_KW_DEFAULT);
    KW("break", TOK_KW_BREAK);
    KW("continue", TOK_KW_CONTINUE);
    KW("return", TOK_KW_RETURN);
    KW("discard", TOK_KW_DISCARD);
    KW("struct", TOK_KW_STRUCT);
    KW("const", TOK_KW_CONST);
    KW("uniform", TOK_KW_UNIFORM);
    KW("in", TOK_KW_IN);
    KW("out", TOK_KW_OUT);
    KW("inout", TOK_KW_INOUT);
    KW("attribute", TOK_KW_ATTRIBUTE);
    KW("varying", TOK_KW_VARYING);
    KW("flat", TOK_KW_FLAT);
    KW("smooth", TOK_KW_SMOOTH);
    KW("noperspective", TOK_KW_NOPERSP);
    KW("centroid", TOK_KW_CENTROID);
    KW("invariant", TOK_KW_INVARIANT);
    KW("layout", TOK_KW_LAYOUT);
    KW("precision", TOK_KW_PRECISION);
    KW("highp", TOK_KW_HIGHP);
    KW("mediump", TOK_KW_MEDIUMP);
    KW("lowp", TOK_KW_LOWP);
#undef KW
    return TOK_IDENT;
}

static TOKEN
lex_next(PARSER *p)
{
    TOKEN t;
    memset(&t, 0, sizeof(t));
    while (*p->cur)
    {
        if (*p->cur == ' ' || *p->cur == '\t' || *p->cur == '\r' || *p->cur == '\v' || *p->cur == '\f')
            p->cur++;
        else if (*p->cur == '\n') { p->line++; p->cur++; }
        else break;
    }
    t.line = p->line;
    t.text = p->cur;
    if (!*p->cur) { t.kind = TOK_EOF; return t; }

    /* Identifier or keyword */
    if (is_ident_start(*p->cur))
    {
        const char *s = p->cur++;
        while (is_ident_char(*p->cur)) p->cur++;
        t.len = (size_t)(p->cur - s);
        t.kind = kw_lookup(s, t.len);
        return t;
    }

    /* Numeric literal */
    if (isdigit((unsigned char)*p->cur) || (p->cur[0] == '.' && isdigit((unsigned char)p->cur[1])))
    {
        const char *s = p->cur;
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
        {
            char *end = NULL;
            unsigned long long uv = strtoull(s, &end, 16);
            p->cur = end;
            if (*p->cur == 'u' || *p->cur == 'U') { p->cur++; t.kind = TOK_UINT; t.uval = (uint32_t)uv; }
            else { t.kind = TOK_INT; t.ival = (int32_t)(uint32_t)uv; }
            t.len = (size_t)(p->cur - s);
            return t;
        }
        int is_float = 0;
        while (isdigit((unsigned char)*p->cur)) p->cur++;
        if (*p->cur == '.') { is_float = 1; p->cur++; while (isdigit((unsigned char)*p->cur)) p->cur++; }
        if (*p->cur == 'e' || *p->cur == 'E')
        {
            is_float = 1;
            p->cur++;
            if (*p->cur == '+' || *p->cur == '-') p->cur++;
            while (isdigit((unsigned char)*p->cur)) p->cur++;
        }
        if (is_float || *p->cur == 'f' || *p->cur == 'F')
        {
            t.kind = TOK_FLOAT;
            t.fval = (float)strtod(s, NULL);
            if (*p->cur == 'f' || *p->cur == 'F' || *p->cur == 'l' || *p->cur == 'L') p->cur++;
            if (*p->cur == 'f' || *p->cur == 'F') p->cur++;
        }
        else if (*p->cur == 'u' || *p->cur == 'U')
        {
            char *end;
            t.kind = TOK_UINT;
            t.uval = (uint32_t)strtoull(s, &end, 0);
            if (end != p->cur)
                parse_err(p, "invalid digit in unsigned octal literal");
            p->cur++;
        }
        else
        {
            t.kind = TOK_INT;
            t.ival = (int32_t)strtoll(s, NULL, 0);
        }
        t.len = (size_t)(p->cur - s);
        return t;
    }

    /* Multi-char operators */
    char c0 = p->cur[0], c1 = p->cur[1], c2 = c1 ? p->cur[2] : 0;
    if (c0 == '<' && c1 == '<' && c2 == '=') { p->cur += 3; t.len = 3; t.kind = TOK_SHL_ASSIGN; return t; }
    if (c0 == '>' && c1 == '>' && c2 == '=') { p->cur += 3; t.len = 3; t.kind = TOK_SHR_ASSIGN; return t; }
    if (c0 == '+' && c1 == '+') { p->cur += 2; t.len = 2; t.kind = TOK_INC; return t; }
    if (c0 == '-' && c1 == '-') { p->cur += 2; t.len = 2; t.kind = TOK_DEC; return t; }
    if (c0 == '=' && c1 == '=') { p->cur += 2; t.len = 2; t.kind = TOK_EQ; return t; }
    if (c0 == '!' && c1 == '=') { p->cur += 2; t.len = 2; t.kind = TOK_NE; return t; }
    if (c0 == '<' && c1 == '=') { p->cur += 2; t.len = 2; t.kind = TOK_LE; return t; }
    if (c0 == '>' && c1 == '=') { p->cur += 2; t.len = 2; t.kind = TOK_GE; return t; }
    if (c0 == '&' && c1 == '&') { p->cur += 2; t.len = 2; t.kind = TOK_LAND; return t; }
    if (c0 == '|' && c1 == '|') { p->cur += 2; t.len = 2; t.kind = TOK_LOR; return t; }
    if (c0 == '^' && c1 == '^') { p->cur += 2; t.len = 2; t.kind = TOK_LXOR; return t; }
    if (c0 == '<' && c1 == '<') { p->cur += 2; t.len = 2; t.kind = TOK_SHL; return t; }
    if (c0 == '>' && c1 == '>') { p->cur += 2; t.len = 2; t.kind = TOK_SHR; return t; }
    if (c0 == '+' && c1 == '=') { p->cur += 2; t.len = 2; t.kind = TOK_ADD_ASSIGN; return t; }
    if (c0 == '-' && c1 == '=') { p->cur += 2; t.len = 2; t.kind = TOK_SUB_ASSIGN; return t; }
    if (c0 == '*' && c1 == '=') { p->cur += 2; t.len = 2; t.kind = TOK_MUL_ASSIGN; return t; }
    if (c0 == '/' && c1 == '=') { p->cur += 2; t.len = 2; t.kind = TOK_DIV_ASSIGN; return t; }
    if (c0 == '%' && c1 == '=') { p->cur += 2; t.len = 2; t.kind = TOK_MOD_ASSIGN; return t; }
    if (c0 == '&' && c1 == '=') { p->cur += 2; t.len = 2; t.kind = TOK_BAND_ASSIGN; return t; }
    if (c0 == '|' && c1 == '=') { p->cur += 2; t.len = 2; t.kind = TOK_BOR_ASSIGN; return t; }
    if (c0 == '^' && c1 == '=') { p->cur += 2; t.len = 2; t.kind = TOK_BXOR_ASSIGN; return t; }

    p->cur++;
    t.len = 1;
    switch (c0)
    {
        case '(': t.kind = TOK_LPAREN; break;
        case ')': t.kind = TOK_RPAREN; break;
        case '{': t.kind = TOK_LBRACE; break;
        case '}': t.kind = TOK_RBRACE; break;
        case '[': t.kind = TOK_LBRACKET; break;
        case ']': t.kind = TOK_RBRACKET; break;
        case ';': t.kind = TOK_SEMI; break;
        case ',': t.kind = TOK_COMMA; break;
        case '.': t.kind = TOK_DOT; break;
        case '?': t.kind = TOK_QUESTION; break;
        case ':': t.kind = TOK_COLON; break;
        case '+': t.kind = TOK_PLUS; break;
        case '-': t.kind = TOK_MINUS; break;
        case '*': t.kind = TOK_STAR; break;
        case '/': t.kind = TOK_SLASH; break;
        case '%': t.kind = TOK_PERCENT; break;
        case '~': t.kind = TOK_TILDE; break;
        case '!': t.kind = TOK_BANG; break;
        case '&': t.kind = TOK_AMP; break;
        case '|': t.kind = TOK_PIPE; break;
        case '^': t.kind = TOK_CARET; break;
        case '=': t.kind = TOK_ASSIGN; break;
        case '<': t.kind = TOK_LT; break;
        case '>': t.kind = TOK_GT; break;
        default:
            parse_err(p, "unexpected character '%c'", c0);
            t.kind = TOK_EOF;
            break;
    }
    return t;
}

static void
advance(PARSER *p)
{
    if (p->has_peek)
    {
        p->tok = p->peek;
        p->has_peek = 0;
    }
    else
    {
        p->tok = lex_next(p);
    }
}

static TOKEN
peek_tok(PARSER *p)
{
    if (!p->has_peek)
    {
        p->peek = lex_next(p);
        p->has_peek = 1;
    }
    return p->peek;
}

static int
match(PARSER *p, TOK_KIND k)
{
    if (p->tok.kind == k)
    {
        advance(p);
        return 1;
    }
    return 0;
}

static void
expect(PARSER *p, TOK_KIND k, const char *what)
{
    if (!match(p, k))
        parse_err(p, "expected %s", what);
}

static AST_NODE *
ast_new(PARSER *p, AST_KIND k)
{
    AST_NODE *n = (AST_NODE *)parse_alloc(p, sizeof(AST_NODE));
    n->kind = k;
    n->line = p->tok.line;
    return n;
}

static void
ast_list_push(PARSER *p, AST_LIST *l, AST_NODE *n)
{
    if (!n) return;
    if (l->count >= l->cap)
    {
        uint32_t ncap = l->cap ? l->cap * 2u : 8u;
        AST_NODE **ni = (AST_NODE **)parse_alloc(p, (size_t)ncap * sizeof(AST_NODE *));
        if (l->items && l->count)
            memcpy(ni, l->items, (size_t)l->count * sizeof(AST_NODE *));
        l->items = ni;
        l->cap = ncap;
    }
    l->items[l->count++] = n;
}

/* ============================================================================
 * Type Recognition
 * ============================================================================ */

static int
lookup_struct(const GLSL_PARSE_UNIT *u, const char *s, size_t len)
{
    for (uint32_t i = 0; i < u->struct_count; i++)
    {
        if (strlen(u->structs[i].name) == len && memcmp(u->structs[i].name, s, len) == 0)
            return (int)i;
    }
    return -1;
}

static int
try_builtin_type(const char *s, size_t n, GLSL_TYPE *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_idx = -1;
#define TY(str, b, r, c) if (n == sizeof(str)-1 && memcmp(s, str, n) == 0) { out->base=(uint8_t)(b); out->rows=(r); out->cols=(c); return 1; }
    TY("void",  GLSL_BT_VOID,  0, 0);
    TY("float", GLSL_BT_FLOAT, 1, 1);
    TY("vec2",  GLSL_BT_FLOAT, 2, 1);
    TY("vec3",  GLSL_BT_FLOAT, 3, 1);
    TY("vec4",  GLSL_BT_FLOAT, 4, 1);
    TY("int",   GLSL_BT_INT,   1, 1);
    TY("ivec2", GLSL_BT_INT,   2, 1);
    TY("ivec3", GLSL_BT_INT,   3, 1);
    TY("ivec4", GLSL_BT_INT,   4, 1);
    TY("uint",  GLSL_BT_UINT,  1, 1);
    TY("uvec2", GLSL_BT_UINT,  2, 1);
    TY("uvec3", GLSL_BT_UINT,  3, 1);
    TY("uvec4", GLSL_BT_UINT,  4, 1);
    TY("bool",  GLSL_BT_BOOL,  1, 1);
    TY("bvec2", GLSL_BT_BOOL,  2, 1);
    TY("bvec3", GLSL_BT_BOOL,  3, 1);
    TY("bvec4", GLSL_BT_BOOL,  4, 1);
    TY("mat2",   GLSL_BT_FLOAT, 2, 2);
    TY("mat3",   GLSL_BT_FLOAT, 3, 3);
    TY("mat4",   GLSL_BT_FLOAT, 4, 4);
    TY("mat2x2", GLSL_BT_FLOAT, 2, 2);
    TY("mat2x3", GLSL_BT_FLOAT, 3, 2);
    TY("mat2x4", GLSL_BT_FLOAT, 4, 2);
    TY("mat3x2", GLSL_BT_FLOAT, 2, 3);
    TY("mat3x3", GLSL_BT_FLOAT, 3, 3);
    TY("mat3x4", GLSL_BT_FLOAT, 4, 3);
    TY("mat4x2", GLSL_BT_FLOAT, 2, 4);
    TY("mat4x3", GLSL_BT_FLOAT, 3, 4);
    TY("mat4x4", GLSL_BT_FLOAT, 4, 4);
#undef TY
#define SAMP(str, d) if (n == sizeof(str)-1 && memcmp(s, str, n) == 0) { out->base=GLSL_BT_SAMPLER; out->rows=1; out->cols=1; out->sampler_dim=(d); return 1; }
    SAMP("sampler2D",       GLSL_SAMPLER_2D);
    SAMP("sampler1D",       GLSL_SAMPLER_1D);
    SAMP("isampler2D",      GLSL_SAMPLER_2D);
    SAMP("usampler2D",      GLSL_SAMPLER_2D);
    SAMP("sampler2DRect",   GLSL_SAMPLER_2D_RECT);
    SAMP("samplerCube",     GLSL_SAMPLER_CUBE);
    SAMP("sampler3D",       GLSL_SAMPLER_3D);
    SAMP("sampler1DArray",  GLSL_SAMPLER_1D_ARRAY);
    SAMP("sampler2DArray",  GLSL_SAMPLER_2D_ARRAY);
    SAMP("samplerBuffer",   GLSL_SAMPLER_BUFFER);
    SAMP("isamplerBuffer",  GLSL_SAMPLER_BUFFER_INT);
    SAMP("usamplerBuffer",  GLSL_SAMPLER_BUFFER_UINT);
    SAMP("sampler2DShadow", GLSL_SAMPLER_2D_SHADOW);
    SAMP("sampler2DRectShadow", GLSL_SAMPLER_2D_SHADOW);
#undef SAMP
    return 0;
}

static int
is_type_token(PARSER *p, GLSL_TYPE *out)
{
    if (p->tok.kind != TOK_IDENT)
        return 0;
    if (try_builtin_type(p->tok.text, p->tok.len, out))
        return 1;
    int si = lookup_struct(p->unit, p->tok.text, p->tok.len);
    if (si >= 0)
    {
        memset(out, 0, sizeof(*out));
        out->base = GLSL_BT_STRUCT;
        out->struct_idx = (int16_t)si;
        return 1;
    }
    return 0;
}

/* ============================================================================
 * Recursive-Descent Expression Parser
 * ============================================================================ */

static AST_NODE *parse_expr(PARSER *p);
static AST_NODE *parse_assign_expr(PARSER *p);
static AST_NODE *parse_stmt(PARSER *p);

static int64_t
const_int_signed(uint32_t bits)
{
    return bits > INT32_MAX ? (int64_t)bits - (INT64_C(1) << 32) : bits;
}

static int
eval_const_int_bits(const AST_NODE *n, uint32_t *out, int *is_unsigned)
{
    if (!n) return 0;
    if (n->kind == AST_LIT_INT)  { *out = (uint32_t)n->u.ival; *is_unsigned = 0; return 1; }
    if (n->kind == AST_LIT_UINT) { *out = n->u.uval; *is_unsigned = 1; return 1; }
    if (n->kind == AST_UNARY)
    {
        uint32_t v;
        if (!eval_const_int_bits(n->u.unary.operand, &v, is_unsigned)) return 0;
        if (n->u.unary.op == OP_NEG) { *out = 0u - v; return 1; }
        if (n->u.unary.op == OP_POS) { *out = v; return 1; }
        if (n->u.unary.op == OP_BNOT) { *out = ~v; return 1; }
        return 0;
    }
    if (n->kind == AST_BINARY)
    {
        uint32_t l, r;
        int lu, ru;
        if (!eval_const_int_bits(n->u.binary.lhs, &l, &lu) ||
            !eval_const_int_bits(n->u.binary.rhs, &r, &ru))
            return 0;
        AST_OP op = n->u.binary.op;
        *is_unsigned = lu;
        if (op == OP_SHL || op == OP_SHR)
        {
            if (r >= 32u) return 0;
            if (op == OP_SHL) *out = l << r;
            else if (!lu && l > INT32_MAX) *out = ~(~l >> r);
            else *out = l >> r;
            return 1;
        }
        if (lu != ru) return 0;
        switch (op)
        {
            case OP_ADD: *out = l + r; return 1;
            case OP_SUB: *out = l - r; return 1;
            case OP_MUL: *out = l * r; return 1;
            case OP_DIV:
                if (r == 0) return 0;
                *out = lu ? l / r : (uint32_t)(const_int_signed(l) / const_int_signed(r));
                return 1;
            case OP_MOD:
                if (r == 0 || (!lu && (l > INT32_MAX || r > INT32_MAX))) return 0;
                *out = l % r;
                return 1;
            case OP_BAND: *out = l & r; return 1;
            case OP_BXOR: *out = l ^ r; return 1;
            case OP_BOR: *out = l | r; return 1;
            default: return 0;
        }
    }
    return 0;
}

static int
eval_const_int_expr(const AST_NODE *n, int32_t *out)
{
    uint32_t bits;
    int is_unsigned;
    if (!eval_const_int_bits(n, &bits, &is_unsigned)) return 0;
    *out = (int32_t)const_int_signed(bits);
    return 1;
}

static AST_NODE *
parse_primary(PARSER *p)
{
    if (p->unit->failed) return NULL;
    if (p->tok.kind == TOK_FLOAT)
    {
        AST_NODE *n = ast_new(p, AST_LIT_FLOAT);
        n->u.fval = p->tok.fval;
        advance(p);
        return n;
    }
    if (p->tok.kind == TOK_INT)
    {
        AST_NODE *n = ast_new(p, AST_LIT_INT);
        n->u.ival = p->tok.ival;
        advance(p);
        return n;
    }
    if (p->tok.kind == TOK_UINT)
    {
        AST_NODE *n = ast_new(p, AST_LIT_UINT);
        n->u.uval = p->tok.uval;
        advance(p);
        return n;
    }
    if (p->tok.kind == TOK_KW_TRUE || p->tok.kind == TOK_KW_FALSE)
    {
        AST_NODE *n = ast_new(p, AST_LIT_BOOL);
        n->u.bval = (p->tok.kind == TOK_KW_TRUE) ? 1 : 0;
        advance(p);
        return n;
    }
    if (match(p, TOK_LPAREN))
    {
        AST_NODE *e = parse_expr(p);
        expect(p, TOK_RPAREN, "')'");
        return e;
    }
    GLSL_TYPE ty;
    if (is_type_token(p, &ty))
    {
        TOKEN t = p->tok;
        advance(p);
        /* Array constructor: vec2[4](...) or vec2[](...) */
        if (match(p, TOK_LBRACKET))
        {
            int32_t cnt = 0;
            if (p->tok.kind != TOK_RBRACKET)
            {
                AST_NODE *ce = parse_assign_expr(p);
                if (!eval_const_int_expr(ce, &cnt) || cnt <= 0 || cnt > GLSL_MAX_ARRAY_LEN)
                {
                    parse_err(p, "invalid array constructor size");
                    return NULL;
                }
            }
            expect(p, TOK_RBRACKET, "']'");
            expect(p, TOK_LPAREN, "'('");
            AST_NODE *ac = ast_new(p, AST_ARRAY_CTOR);
            ac->u.array_ctor.elem_type = ty;
            if (p->tok.kind != TOK_RPAREN)
            {
                do {
                    ast_list_push(p, &ac->u.array_ctor.args, parse_assign_expr(p));
                } while (match(p, TOK_COMMA));
            }
            expect(p, TOK_RPAREN, "')'");
            uint32_t argc = ac->u.array_ctor.args.count;
            if (argc == 0 || argc > GLSL_MAX_ARRAY_LEN || (cnt != 0 && argc != (uint32_t)cnt))
                parse_err(p, "invalid array constructor argument count");
            else
                ac->u.array_ctor.count = (uint16_t)argc;
            return ac;
        }
        /* Type constructor call: vec4(...) / float(...) / MyStruct(...) */
        if (match(p, TOK_LPAREN))
        {
            AST_NODE *c = ast_new(p, AST_CALL);
            c->u.call.name = parse_strdup(p, t.text, t.len);
            c->u.call.ctor_type = ty;
            c->u.call.is_type_ctor = 1;
            if (p->tok.kind != TOK_RPAREN)
            {
                do {
                    ast_list_push(p, &c->u.call.args, parse_assign_expr(p));
                } while (match(p, TOK_COMMA));
            }
            expect(p, TOK_RPAREN, "')'");
            return c;
        }
        parse_err(p, "unexpected type name '%.*s' in expression", (int)t.len, t.text);
        return NULL;
    }
    if (p->tok.kind == TOK_IDENT)
    {
        TOKEN t = p->tok;
        advance(p);
        if (match(p, TOK_LPAREN))
        {
            AST_NODE *c = ast_new(p, AST_CALL);
            c->u.call.name = parse_strdup(p, t.text, t.len);
            c->u.call.is_type_ctor = 0;
            if (p->tok.kind != TOK_RPAREN)
            {
                do {
                    ast_list_push(p, &c->u.call.args, parse_assign_expr(p));
                } while (match(p, TOK_COMMA));
            }
            expect(p, TOK_RPAREN, "')'");
            return c;
        }
        AST_NODE *id = ast_new(p, AST_IDENT);
        id->u.ident.name = parse_strdup(p, t.text, t.len);
        return id;
    }
    parse_err(p, "unexpected token '%.*s' in expression", (int)p->tok.len, p->tok.text ? p->tok.text : "");
    return NULL;
}

static AST_NODE *
parse_postfix(PARSER *p)
{
    AST_NODE *e = parse_primary(p);
    while (!p->unit->failed)
    {
        if (match(p, TOK_DOT))
        {
            if (p->tok.kind != TOK_IDENT) { parse_err(p, "expected field/swizzle after '.'"); break; }
            TOKEN ft = p->tok;
            advance(p);
            /* Handle .length() method on arrays/vectors */
            if (ft.len == 6 && memcmp(ft.text, "length", 6) == 0 && match(p, TOK_LPAREN))
            {
                expect(p, TOK_RPAREN, "')'");
                AST_NODE *f = ast_new(p, AST_FIELD);
                f->u.field.base = e;
                f->u.field.field = parse_strdup(p, ".length()", 9);
                e = f;
            }
            else
            {
                AST_NODE *f = ast_new(p, AST_FIELD);
                f->u.field.base = e;
                f->u.field.field = parse_strdup(p, ft.text, ft.len);
                e = f;
            }
        }
        else if (match(p, TOK_LBRACKET))
        {
            AST_NODE *idx = parse_expr(p);
            expect(p, TOK_RBRACKET, "']'");
            AST_NODE *n = ast_new(p, AST_INDEX);
            n->u.index.base = e;
            n->u.index.index = idx;
            e = n;
        }
        else if (match(p, TOK_INC))
        {
            AST_NODE *n = ast_new(p, AST_INCDEC);
            n->u.incdec.op = OP_POST_INC;
            n->u.incdec.operand = e;
            e = n;
        }
        else if (match(p, TOK_DEC))
        {
            AST_NODE *n = ast_new(p, AST_INCDEC);
            n->u.incdec.op = OP_POST_DEC;
            n->u.incdec.operand = e;
            e = n;
        }
        else break;
    }
    return e;
}

static AST_NODE *
parse_unary(PARSER *p)
{
    if (match(p, TOK_INC)) { AST_NODE *n = ast_new(p, AST_INCDEC); n->u.incdec.op = OP_PRE_INC; n->u.incdec.operand = parse_unary(p); return n; }
    if (match(p, TOK_DEC)) { AST_NODE *n = ast_new(p, AST_INCDEC); n->u.incdec.op = OP_PRE_DEC; n->u.incdec.operand = parse_unary(p); return n; }
    if (match(p, TOK_MINUS)) { AST_NODE *n = ast_new(p, AST_UNARY); n->u.unary.op = OP_NEG;  n->u.unary.operand = parse_unary(p); return n; }
    if (match(p, TOK_PLUS))  { AST_NODE *n = ast_new(p, AST_UNARY); n->u.unary.op = OP_POS;  n->u.unary.operand = parse_unary(p); return n; }
    if (match(p, TOK_BANG))  { AST_NODE *n = ast_new(p, AST_UNARY); n->u.unary.op = OP_LNOT; n->u.unary.operand = parse_unary(p); return n; }
    if (match(p, TOK_TILDE)) { AST_NODE *n = ast_new(p, AST_UNARY); n->u.unary.op = OP_BNOT; n->u.unary.operand = parse_unary(p); return n; }
    return parse_postfix(p);
}

static AST_NODE *make_bin(PARSER *p, AST_OP op, AST_NODE *l, AST_NODE *r)
{
    AST_NODE *n = ast_new(p, AST_BINARY);
    n->u.binary.op = op;
    n->u.binary.lhs = l;
    n->u.binary.rhs = r;
    return n;
}

static AST_NODE *parse_mul(PARSER *p)
{
    AST_NODE *e = parse_unary(p);
    while (!p->unit->failed)
    {
        if (match(p, TOK_STAR))         e = make_bin(p, OP_MUL, e, parse_unary(p));
        else if (match(p, TOK_SLASH))   e = make_bin(p, OP_DIV, e, parse_unary(p));
        else if (match(p, TOK_PERCENT)) e = make_bin(p, OP_MOD, e, parse_unary(p));
        else break;
    }
    return e;
}

static AST_NODE *parse_add(PARSER *p)
{
    AST_NODE *e = parse_mul(p);
    while (!p->unit->failed)
    {
        if (match(p, TOK_PLUS))       e = make_bin(p, OP_ADD, e, parse_mul(p));
        else if (match(p, TOK_MINUS)) e = make_bin(p, OP_SUB, e, parse_mul(p));
        else break;
    }
    return e;
}

static AST_NODE *parse_shift(PARSER *p)
{
    AST_NODE *e = parse_add(p);
    while (!p->unit->failed)
    {
        if (match(p, TOK_SHL))      e = make_bin(p, OP_SHL, e, parse_add(p));
        else if (match(p, TOK_SHR)) e = make_bin(p, OP_SHR, e, parse_add(p));
        else break;
    }
    return e;
}

static AST_NODE *parse_rel(PARSER *p)
{
    AST_NODE *e = parse_shift(p);
    while (!p->unit->failed)
    {
        if (match(p, TOK_LT))      e = make_bin(p, OP_LT, e, parse_shift(p));
        else if (match(p, TOK_LE)) e = make_bin(p, OP_LE, e, parse_shift(p));
        else if (match(p, TOK_GT)) e = make_bin(p, OP_GT, e, parse_shift(p));
        else if (match(p, TOK_GE)) e = make_bin(p, OP_GE, e, parse_shift(p));
        else break;
    }
    return e;
}

static AST_NODE *parse_eq(PARSER *p)
{
    AST_NODE *e = parse_rel(p);
    while (!p->unit->failed)
    {
        if (match(p, TOK_EQ))      e = make_bin(p, OP_EQ, e, parse_rel(p));
        else if (match(p, TOK_NE)) e = make_bin(p, OP_NE, e, parse_rel(p));
        else break;
    }
    return e;
}

static AST_NODE *parse_band(PARSER *p) { AST_NODE *e = parse_eq(p); while (match(p, TOK_AMP)) e = make_bin(p, OP_BAND, e, parse_eq(p)); return e; }
static AST_NODE *parse_bxor(PARSER *p) { AST_NODE *e = parse_band(p); while (match(p, TOK_CARET)) e = make_bin(p, OP_BXOR, e, parse_band(p)); return e; }
static AST_NODE *parse_bor(PARSER *p)  { AST_NODE *e = parse_bxor(p); while (match(p, TOK_PIPE)) e = make_bin(p, OP_BOR, e, parse_bxor(p)); return e; }
static AST_NODE *parse_land(PARSER *p) { AST_NODE *e = parse_bor(p); while (match(p, TOK_LAND)) e = make_bin(p, OP_LAND, e, parse_bor(p)); return e; }
static AST_NODE *parse_lxor(PARSER *p) { AST_NODE *e = parse_land(p); while (match(p, TOK_LXOR)) e = make_bin(p, OP_LXOR, e, parse_land(p)); return e; }
static AST_NODE *parse_lor(PARSER *p)  { AST_NODE *e = parse_lxor(p); while (match(p, TOK_LOR)) e = make_bin(p, OP_LOR, e, parse_lxor(p)); return e; }

static AST_NODE *
parse_ternary(PARSER *p)
{
    AST_NODE *e = parse_lor(p);
    if (match(p, TOK_QUESTION))
    {
        AST_NODE *t = parse_expr(p);
        expect(p, TOK_COLON, "':'");
        AST_NODE *f = parse_assign_expr(p);
        AST_NODE *n = ast_new(p, AST_TERNARY);
        n->u.ternary.cond = e;
        n->u.ternary.then_e = t;
        n->u.ternary.else_e = f;
        return n;
    }
    return e;
}

static AST_OP
tok_to_assign_op(TOK_KIND k)
{
    switch (k)
    {
        case TOK_ASSIGN:      return OP_ASSIGN;
        case TOK_ADD_ASSIGN:  return OP_ADD_ASSIGN;
        case TOK_SUB_ASSIGN:  return OP_SUB_ASSIGN;
        case TOK_MUL_ASSIGN:  return OP_MUL_ASSIGN;
        case TOK_DIV_ASSIGN:  return OP_DIV_ASSIGN;
        case TOK_MOD_ASSIGN:  return OP_MOD_ASSIGN;
        case TOK_BAND_ASSIGN: return OP_BAND_ASSIGN;
        case TOK_BOR_ASSIGN:  return OP_BOR_ASSIGN;
        case TOK_BXOR_ASSIGN: return OP_BXOR_ASSIGN;
        case TOK_SHL_ASSIGN:  return OP_SHL_ASSIGN;
        case TOK_SHR_ASSIGN:  return OP_SHR_ASSIGN;
        default:              return OP_NONE;
    }
}

static AST_NODE *
parse_assign_expr(PARSER *p)
{
    AST_NODE *lhs = parse_ternary(p);
    AST_OP aop = tok_to_assign_op(p->tok.kind);
    if (aop != OP_NONE)
    {
        advance(p);
        AST_NODE *rhs = parse_assign_expr(p);
        AST_NODE *n = ast_new(p, AST_ASSIGN);
        n->u.assign.op = aop;
        n->u.assign.lhs = lhs;
        n->u.assign.rhs = rhs;
        return n;
    }
    return lhs;
}

static AST_NODE *
parse_expr(PARSER *p)
{
    AST_NODE *e = parse_assign_expr(p);
    while (match(p, TOK_COMMA))
        e = make_bin(p, OP_COMMA, e, parse_assign_expr(p));
    return e;
}

/* ============================================================================
 * Qualifiers, Types, Declarations & Statements
 * ============================================================================ */

typedef struct _PARSED_QUALS
{
    GLSL_STORAGE storage;
    GLSL_STORAGE direction;
    int          location;
    int          binding;
    int          is_flat;
    int          is_nopersp;
    int          is_const;
} PARSED_QUALS;

static void
parse_qualifiers(PARSER *p, PARSED_QUALS *q)
{
    memset(q, 0, sizeof(*q));
    q->location = -1;
    q->binding = -1;
    for (;;)
    {
        if (match(p, TOK_KW_CONST))
        {
            q->is_const = 1;
            q->storage = GLSL_STOR_CONST;
            continue;
        }
        if (match(p, TOK_KW_UNIFORM))   { q->storage = GLSL_STOR_UNIFORM; continue; }
        if (match(p, TOK_KW_ATTRIBUTE)) { q->storage = GLSL_STOR_IN; continue; }
        if (match(p, TOK_KW_VARYING))   { q->storage = GLSL_STOR_VARYING; continue; }
        if (match(p, TOK_KW_IN))        { q->direction = q->storage = GLSL_STOR_IN; continue; }
        if (match(p, TOK_KW_OUT))       { q->direction = q->storage = GLSL_STOR_OUT; continue; }
        if (match(p, TOK_KW_INOUT))     { q->direction = q->storage = GLSL_STOR_INOUT; continue; }
        if (match(p, TOK_KW_FLAT))      { q->is_flat = 1; continue; }
        if (match(p, TOK_KW_NOPERSP))   { q->is_nopersp = 1; continue; }
        if (match(p, TOK_KW_SMOOTH) ||
            match(p, TOK_KW_CENTROID) || match(p, TOK_KW_INVARIANT) ||
            match(p, TOK_KW_HIGHP) || match(p, TOK_KW_MEDIUMP) || match(p, TOK_KW_LOWP))
            continue;
        if (match(p, TOK_KW_LAYOUT))
        {
            expect(p, TOK_LPAREN, "'('");
            while (!p->unit->failed && p->tok.kind != TOK_RPAREN && p->tok.kind != TOK_EOF)
            {
                if (p->tok.kind == TOK_IDENT)
                {
                    TOKEN k = p->tok;
                    advance(p);
                    if (match(p, TOK_ASSIGN))
                    {
                        int32_t v = 0;
                        AST_NODE *ce = parse_assign_expr(p);
                        eval_const_int_expr(ce, &v);
                        if (k.len == 8 && memcmp(k.text, "location", 8) == 0) q->location = v;
                        else if (k.len == 7 && memcmp(k.text, "binding", 7) == 0) q->binding = v;
                    }
                }
                else
                {
                    advance(p);
                }
                match(p, TOK_COMMA);
            }
            expect(p, TOK_RPAREN, "')'");
            continue;
        }
        break;
    }
}

static void
parse_optional_array_dim(PARSER *p, GLSL_TYPE *ty)
{
    if (match(p, TOK_LBRACKET))
    {
        if (p->tok.kind == TOK_RBRACKET)
        {
            ty->is_unsized_array = 1;
            ty->array_len = 0;
        }
        else
        {
            AST_NODE *ce = parse_assign_expr(p);
            int32_t cnt = 0;
            if (!eval_const_int_expr(ce, &cnt) || cnt <= 0 || cnt > GLSL_MAX_ARRAY_LEN)
                parse_err(p, "invalid array size");
            else
                ty->array_len = (uint16_t)cnt;
        }
        expect(p, TOK_RBRACKET, "']'");
    }
}

static int
parse_struct_def(PARSER *p, GLSL_TYPE *out_type)
{
    expect(p, TOK_KW_STRUCT, "'struct'");
    char sname[64] = {0};
    if (p->tok.kind == TOK_IDENT)
    {
        size_t n = p->tok.len < 63 ? p->tok.len : 63;
        memcpy(sname, p->tok.text, n);
        advance(p);
    }
    if (p->unit->struct_count >= GLSL_MAX_STRUCTS)
    {
        parse_err(p, "too many structs");
        return 0;
    }
    uint32_t si = p->unit->struct_count++;
    GLSL_STRUCT_DEF *sd = &p->unit->structs[si];
    memset(sd, 0, sizeof(*sd));
    snprintf(sd->name, sizeof(sd->name), "%s", sname);
    expect(p, TOK_LBRACE, "'{'");
    while (!p->unit->failed && p->tok.kind != TOK_RBRACE && p->tok.kind != TOK_EOF)
    {
        PARSED_QUALS fq;
        parse_qualifiers(p, &fq);
        GLSL_TYPE ft;
        if (!is_type_token(p, &ft)) { parse_err(p, "expected field type in struct"); break; }
        advance(p);
        parse_optional_array_dim(p, &ft);
        do {
            GLSL_TYPE cur_ft = ft;
            if (p->tok.kind != TOK_IDENT) { parse_err(p, "expected field name"); break; }
            TOKEN fn = p->tok;
            advance(p);
            parse_optional_array_dim(p, &cur_ft);
            if (sd->field_count < GLSL_MAX_STRUCT_FIELDS)
            {
                GLSL_STRUCT_FIELD *f = &sd->fields[sd->field_count++];
                size_t l = fn.len < 63 ? fn.len : 63;
                memcpy(f->name, fn.text, l);
                f->name[l] = '\0';
                f->type = cur_ft;
            }
        } while (match(p, TOK_COMMA));
        expect(p, TOK_SEMI, "';'");
    }
    expect(p, TOK_RBRACE, "'}'");
    if (out_type)
    {
        memset(out_type, 0, sizeof(*out_type));
        out_type->base = GLSL_BT_STRUCT;
        out_type->struct_idx = (int16_t)si;
    }
    return 1;
}

static AST_NODE *
parse_var_decl_rest(PARSER *p, const PARSED_QUALS *q, GLSL_TYPE base_ty, TOKEN first_name, int expect_semi)
{
    AST_NODE *head = NULL, *tail = NULL;
    for (int idx = 0; ; idx++)
    {
        TOKEN nm;
        if (idx == 0)
            nm = first_name;
        else
        {
            if (p->tok.kind != TOK_IDENT) { parse_err(p, "expected variable name"); break; }
            nm = p->tok;
            advance(p);
        }
        GLSL_TYPE ty = base_ty;
        ty.is_flat = (uint8_t)q->is_flat;
        ty.is_nopersp = (uint8_t)q->is_nopersp;
        parse_optional_array_dim(p, &ty);
        AST_NODE *init = NULL;
        if (match(p, TOK_ASSIGN))
            init = parse_assign_expr(p);
        if (ty.is_unsized_array && init && init->kind == AST_ARRAY_CTOR)
        {
            ty.array_len = init->u.array_ctor.count;
            ty.is_unsized_array = 0;
        }
        AST_NODE *d = ast_new(p, AST_VAR_DECL);
        d->u.var_decl.name = parse_strdup(p, nm.text, nm.len);
        d->u.var_decl.type = ty;
        d->u.var_decl.storage = q->storage;
        d->u.var_decl.location = q->location;
        d->u.var_decl.binding = q->binding;
        d->u.var_decl.init = init;
        if (!head) head = tail = d;
        else { tail->u.var_decl.next_decl = d; tail = d; }
        if (!match(p, TOK_COMMA)) break;
    }
    if (expect_semi)
        expect(p, TOK_SEMI, "';'");
    return head;
}

static int
starts_var_decl(PARSER *p)
{
    if (p->tok.kind == TOK_KW_CONST || p->tok.kind == TOK_KW_HIGHP ||
        p->tok.kind == TOK_KW_MEDIUMP || p->tok.kind == TOK_KW_LOWP)
        return 1;
    GLSL_TYPE dummy;
    if (is_type_token(p, &dummy))
    {
        TOKEN pk = peek_tok(p);
        if (pk.kind == TOK_IDENT || pk.kind == TOK_LBRACKET)
        {
            /* Disambiguate `vec2[4](...)` array ctor vs `vec2[4] a;` decl:
               if pk is '[', only treat as decl if followed by ... ']' ident; practically
               locals almost always use `vec2 a[4]`, so `pk == TOK_IDENT` handles 99.9%. */
            if (pk.kind == TOK_IDENT)
                return 1;
        }
    }
    return 0;
}

static AST_NODE *
parse_block(PARSER *p)
{
    expect(p, TOK_LBRACE, "'{'");
    AST_NODE *b = ast_new(p, AST_BLOCK);
    while (!p->unit->failed && p->tok.kind != TOK_RBRACE && p->tok.kind != TOK_EOF)
    {
        AST_NODE *s = parse_stmt(p);
        if (s) ast_list_push(p, &b->u.block.stmts, s);
    }
    expect(p, TOK_RBRACE, "'}'");
    return b;
}

static AST_NODE *
parse_loop_body(PARSER *p)
{
    ++p->loop_depth;
    AST_NODE *body = parse_stmt(p);
    --p->loop_depth;
    return body;
}

static AST_NODE *
parse_stmt(PARSER *p)
{
    if (p->unit->failed) return NULL;
    if (match(p, TOK_SEMI)) return NULL;
    if (p->tok.kind == TOK_LBRACE) return parse_block(p);
    if (match(p, TOK_KW_IF))
    {
        expect(p, TOK_LPAREN, "'('");
        AST_NODE *c = parse_expr(p);
        expect(p, TOK_RPAREN, "')'");
        AST_NODE *ts = parse_stmt(p);
        AST_NODE *es = match(p, TOK_KW_ELSE) ? parse_stmt(p) : NULL;
        AST_NODE *n = ast_new(p, AST_IF);
        n->u.if_stmt.cond = c;
        n->u.if_stmt.then_s = ts;
        n->u.if_stmt.else_s = es;
        return n;
    }
    if (match(p, TOK_KW_FOR))
    {
        expect(p, TOK_LPAREN, "'('");
        AST_NODE *init = NULL;
        if (!match(p, TOK_SEMI))
        {
            if (starts_var_decl(p))
            {
                PARSED_QUALS q;
                parse_qualifiers(p, &q);
                GLSL_TYPE ty;
                if (!is_type_token(p, &ty)) { parse_err(p, "expected type in for-init"); return NULL; }
                advance(p);
                parse_optional_array_dim(p, &ty);
                if (p->tok.kind != TOK_IDENT) { parse_err(p, "expected variable name in for-init"); return NULL; }
                TOKEN nm = p->tok;
                advance(p);
                init = parse_var_decl_rest(p, &q, ty, nm, 1);
            }
            else
            {
                init = ast_new(p, AST_EXPR_STMT);
                init->u.expr_stmt.expr = parse_expr(p);
                expect(p, TOK_SEMI, "';'");
            }
        }
        AST_NODE *cond = NULL;
        if (p->tok.kind != TOK_SEMI) cond = parse_expr(p);
        expect(p, TOK_SEMI, "';'");
        AST_NODE *step = NULL;
        if (p->tok.kind != TOK_RPAREN) step = parse_expr(p);
        expect(p, TOK_RPAREN, "')'");
        AST_NODE *body = parse_loop_body(p);
        AST_NODE *n = ast_new(p, AST_FOR);
        n->u.for_stmt.init = init;
        n->u.for_stmt.cond = cond;
        n->u.for_stmt.step = step;
        n->u.for_stmt.body = body;
        return n;
    }
    if (match(p, TOK_KW_WHILE))
    {
        expect(p, TOK_LPAREN, "'('");
        AST_NODE *c = parse_expr(p);
        expect(p, TOK_RPAREN, "')'");
        AST_NODE *b = parse_loop_body(p);
        AST_NODE *n = ast_new(p, AST_WHILE);
        n->u.while_stmt.cond = c;
        n->u.while_stmt.body = b;
        return n;
    }
    if (match(p, TOK_KW_DO))
    {
        AST_NODE *b = parse_loop_body(p);
        expect(p, TOK_KW_WHILE, "'while'");
        expect(p, TOK_LPAREN, "'('");
        AST_NODE *c = parse_expr(p);
        expect(p, TOK_RPAREN, "')'");
        expect(p, TOK_SEMI, "';'");
        AST_NODE *n = ast_new(p, AST_DO_WHILE);
        n->u.while_stmt.cond = c;
        n->u.while_stmt.body = b;
        return n;
    }
    if (match(p, TOK_KW_SWITCH))
    {
        expect(p, TOK_LPAREN, "'('");
        AST_NODE *e = parse_expr(p);
        expect(p, TOK_RPAREN, "')'");
        expect(p, TOK_LBRACE, "'{'");
        AST_NODE *sw = ast_new(p, AST_SWITCH);
        sw->u.switch_stmt.expr = e;
        AST_NODE *cur_case = NULL;
        int has_default = 0;
        int has_case_statement = 0;
        ++p->switch_depth;
        while (!p->unit->failed && p->tok.kind != TOK_RBRACE && p->tok.kind != TOK_EOF)
        {
            if (match(p, TOK_KW_CASE))
            {
                AST_NODE *ce = parse_assign_expr(p);
                int32_t v = 0;
                if (!eval_const_int_expr(ce, &v))
                {
                    parse_err(p, "cannot evaluate case label as a constant integer");
                    break;
                }
                for (uint32_t i = 0; i < sw->u.switch_stmt.cases.count; ++i)
                {
                    const AST_NODE *label = sw->u.switch_stmt.cases.items[i];
                    if (!label->u.case_stmt.is_default && label->u.case_stmt.val == v)
                    {
                        parse_err(p, "duplicate case label");
                        break;
                    }
                }
                if (p->unit->failed) break;
                expect(p, TOK_COLON, "':'");
                cur_case = ast_new(p, AST_CASE);
                cur_case->u.case_stmt.is_default = 0;
                cur_case->u.case_stmt.val = v;
                ast_list_push(p, &sw->u.switch_stmt.cases, cur_case);
                has_case_statement = 0;
            }
            else if (match(p, TOK_KW_DEFAULT))
            {
                if (has_default)
                {
                    parse_err(p, "duplicate default label");
                    break;
                }
                has_default = 1;
                expect(p, TOK_COLON, "':'");
                cur_case = ast_new(p, AST_CASE);
                cur_case->u.case_stmt.is_default = 1;
                ast_list_push(p, &sw->u.switch_stmt.cases, cur_case);
                has_case_statement = 0;
            }
            else
            {
                if (!cur_case)
                {
                    parse_err(p, "statement before the first switch label");
                    break;
                }
                AST_NODE *s = parse_stmt(p);
                has_case_statement = 1;
                if (s)
                    ast_list_push(p, &cur_case->u.case_stmt.stmts, s);
            }
        }
        --p->switch_depth;
        if (!p->unit->failed && p->tok.kind == TOK_RBRACE && cur_case && !has_case_statement)
            parse_err(p, "expected a statement after the final switch label");
        expect(p, TOK_RBRACE, "'}'");
        return sw;
    }
    if (match(p, TOK_KW_BREAK))
    {
        if (p->loop_depth == 0 && p->switch_depth == 0)
            parse_err(p, "break requires an enclosing loop or switch");
        expect(p, TOK_SEMI, "';'");
        return ast_new(p, AST_BREAK);
    }
    if (match(p, TOK_KW_CONTINUE))
    {
        if (p->loop_depth == 0)
            parse_err(p, "continue requires an enclosing loop");
        expect(p, TOK_SEMI, "';'");
        return ast_new(p, AST_CONTINUE);
    }
    if (match(p, TOK_KW_DISCARD))
    {
        if (!p->is_fragment)
            parse_err(p, "discard is only valid in fragment shaders");
        expect(p, TOK_SEMI, "';'");
        return ast_new(p, AST_DISCARD);
    }
    if (match(p, TOK_KW_RETURN))
    {
        AST_NODE *n = ast_new(p, AST_RETURN);
        int has_value = p->tok.kind != TOK_SEMI;
        if (has_value != p->function_returns_value)
        {
            parse_err(p, has_value ? "void function cannot return a value"
                                   : "non-void function must return a value");
            return n;
        }
        if (has_value)
            n->u.ret_stmt.expr = parse_expr(p);
        expect(p, TOK_SEMI, "';'");
        return n;
    }
    if (starts_var_decl(p))
    {
        PARSED_QUALS q;
        parse_qualifiers(p, &q);
        GLSL_TYPE ty;
        if (!is_type_token(p, &ty)) { parse_err(p, "expected type in local declaration"); return NULL; }
        advance(p);
        parse_optional_array_dim(p, &ty);
        if (p->tok.kind != TOK_IDENT) { parse_err(p, "expected variable name"); return NULL; }
        TOKEN nm = p->tok;
        advance(p);
        return parse_var_decl_rest(p, &q, ty, nm, 1);
    }
    AST_NODE *s = ast_new(p, AST_EXPR_STMT);
    s->u.expr_stmt.expr = parse_expr(p);
    expect(p, TOK_SEMI, "';'");
    return s;
}

static AST_NODE *
parse_top_decl(PARSER *p)
{
    if (match(p, TOK_SEMI)) return NULL;
    if (match(p, TOK_KW_PRECISION))
    {
        /* precision highp float; -> skip to ';' */
        while (p->tok.kind != TOK_SEMI && p->tok.kind != TOK_EOF) advance(p);
        match(p, TOK_SEMI);
        return NULL;
    }

    PARSED_QUALS q;
    parse_qualifiers(p, &q);

    /* Standalone layout(...) in/out; (e.g. layout(origin_upper_left) in vec4 gl_FragCoord;) */
    if (match(p, TOK_SEMI))
        return NULL;

    /* Struct definition (optionally followed by variable decls) */
    if (p->tok.kind == TOK_KW_STRUCT)
    {
        GLSL_TYPE sty;
        parse_struct_def(p, &sty);
        if (match(p, TOK_SEMI))
            return NULL;
        if (p->tok.kind == TOK_IDENT)
        {
            TOKEN nm = p->tok;
            advance(p);
            return parse_var_decl_rest(p, &q, sty, nm, 1);
        }
        expect(p, TOK_SEMI, "';'");
        return NULL;
    }

    /* Interface / Uniform block: uniform BlockName { ... } [inst]; or out BlockName { ... } inst; */
    if ((q.storage == GLSL_STOR_UNIFORM || q.storage == GLSL_STOR_IN || q.storage == GLSL_STOR_OUT) &&
        p->tok.kind == TOK_IDENT && peek_tok(p).kind == TOK_LBRACE)
    {
        AST_NODE *ib = ast_new(p, AST_INTERFACE_BLOCK);
        size_t bl = p->tok.len < 63 ? p->tok.len : 63;
        memcpy(ib->u.iface_block.block_name, p->tok.text, bl);
        ib->u.iface_block.storage = q.storage;
        ib->u.iface_block.binding = q.binding;
        ib->u.iface_block.location = q.location;
        advance(p);
        expect(p, TOK_LBRACE, "'{'");

        AST_BLOCK_FIELD tmp[64];
        uint32_t fcnt = 0;
        while (!p->unit->failed && p->tok.kind != TOK_RBRACE && p->tok.kind != TOK_EOF)
        {
            PARSED_QUALS fq;
            parse_qualifiers(p, &fq);
            GLSL_TYPE ft;
            if (!is_type_token(p, &ft)) { parse_err(p, "expected member type in block"); break; }
            advance(p);
            parse_optional_array_dim(p, &ft);
            ft.is_flat = (uint8_t)(fq.is_flat | q.is_flat);
            ft.is_nopersp = (uint8_t)(fq.is_nopersp | q.is_nopersp);
            do {
                GLSL_TYPE cur_ft = ft;
                if (p->tok.kind != TOK_IDENT) { parse_err(p, "expected member name in block"); break; }
                TOKEN fn = p->tok;
                advance(p);
                parse_optional_array_dim(p, &cur_ft);
                if (fcnt < 64u)
                {
                    memset(&tmp[fcnt], 0, sizeof(tmp[fcnt]));
                    size_t nl = fn.len < 63 ? fn.len : 63;
                    memcpy(tmp[fcnt].name, fn.text, nl);
                    tmp[fcnt].type = cur_ft;
                    tmp[fcnt].location = fq.location;
                    fcnt++;
                }
            } while (match(p, TOK_COMMA));
            expect(p, TOK_SEMI, "';'");
        }
        expect(p, TOK_RBRACE, "'}'");
        if (p->tok.kind == TOK_IDENT)
        {
            size_t il = p->tok.len < 63 ? p->tok.len : 63;
            memcpy(ib->u.iface_block.inst_name, p->tok.text, il);
            advance(p);
        }
        expect(p, TOK_SEMI, "';'");
        if (fcnt > 0u)
        {
            ib->u.iface_block.fields = (AST_BLOCK_FIELD *)parse_alloc(
                p, (size_t)fcnt * sizeof(AST_BLOCK_FIELD));
            memcpy(ib->u.iface_block.fields, tmp, (size_t)fcnt * sizeof(AST_BLOCK_FIELD));
            ib->u.iface_block.field_count = fcnt;
        }
        return ib;
    }

    GLSL_TYPE ty;
    if (!is_type_token(p, &ty))
    {
        parse_err(p, "expected type at top level, got '%.*s'", (int)p->tok.len, p->tok.text ? p->tok.text : "");
        return NULL;
    }
    advance(p);
    parse_optional_array_dim(p, &ty);

    if (p->tok.kind != TOK_IDENT)
    {
        parse_err(p, "expected identifier after type");
        return NULL;
    }
    TOKEN nm = p->tok;
    advance(p);

    /* Function prototype or definition */
    if (match(p, TOK_LPAREN))
    {
        AST_NODE *fn = ast_new(p, AST_FUNC_DEF);
        fn->u.func_def.name = parse_strdup(p, nm.text, nm.len);
        fn->u.func_def.ret_type = ty;
        if (p->tok.kind != TOK_RPAREN)
        {
            do {
                PARSED_QUALS pq;
                parse_qualifiers(p, &pq);
                GLSL_TYPE pty;
                if (!is_type_token(p, &pty)) { parse_err(p, "expected parameter type"); break; }
                advance(p);
                if (pty.base == GLSL_BT_VOID)
                {
                    if (p->tok.kind != TOK_RPAREN || fn->u.func_def.param_count != 0u ||
                        pq.storage != GLSL_STOR_NONE)
                        parse_err(p, "void must be the only parameter");
                    break;
                }
                if (fn->u.func_def.param_count == GLSL_MAX_PARAMS)
                {
                    parse_err(p, "too many parameters for function '%s'", fn->u.func_def.name);
                    break;
                }
                if (pq.is_const && (pq.direction == GLSL_STOR_OUT || pq.direction == GLSL_STOR_INOUT))
                {
                    parse_err(p, "const parameter must be input-only");
                    break;
                }
                parse_optional_array_dim(p, &pty);
                char pname[64] = {0};
                if (p->tok.kind == TOK_IDENT)
                {
                    size_t pl = p->tok.len < 63 ? p->tok.len : 63;
                    memcpy(pname, p->tok.text, pl);
                    advance(p);
                    parse_optional_array_dim(p, &pty);
                }
                AST_PARAM *pm = &fn->u.func_def.params[fn->u.func_def.param_count++];
                snprintf(pm->name, sizeof(pm->name), "%s", pname);
                pm->type = pty;
                pm->dir = pq.direction == GLSL_STOR_NONE ? GLSL_STOR_IN : pq.direction;
                pm->is_const = pq.is_const;
            } while (match(p, TOK_COMMA));
        }
        if (p->unit->failed)
            return fn;
        expect(p, TOK_RPAREN, "')'");
        if (match(p, TOK_SEMI))
        {
            fn->u.func_def.body = NULL;
            return fn;
        }
        p->function_returns_value = ty.base != GLSL_BT_VOID;
        fn->u.func_def.body = parse_block(p);
        return fn;
    }

    return parse_var_decl_rest(p, &q, ty, nm, 1);
}

static void
validate_function_declaration(PARSER *p, const AST_LIST *decls, const AST_NODE *fn)
{
    for (uint32_t i = 0; i < decls->count; ++i)
    {
        const AST_NODE *prev = decls->items[i];
        if (prev->kind != AST_FUNC_DEF ||
            strcmp(prev->u.func_def.name, fn->u.func_def.name) != 0 ||
            prev->u.func_def.param_count != fn->u.func_def.param_count)
            continue;

        uint32_t j;
        int same_qualifiers = 1;
        for (j = 0; j < fn->u.func_def.param_count; ++j)
        {
            const AST_PARAM *a = &prev->u.func_def.params[j];
            const AST_PARAM *b = &fn->u.func_def.params[j];
            if (!glsl_same_value_type(&a->type, &b->type))
                break;
            if (a->dir != b->dir || a->is_const != b->is_const)
                same_qualifiers = 0;
        }
        if (j != fn->u.func_def.param_count)
            continue;
        if (!same_qualifiers ||
            !glsl_same_value_type(&prev->u.func_def.ret_type, &fn->u.func_def.ret_type))
        {
            parse_err(p, "conflicting declaration of function '%s'", fn->u.func_def.name);
            return;
        }
        if (prev->u.func_def.body && fn->u.func_def.body)
        {
            parse_err(p, "multiple definitions of function '%s'", fn->u.func_def.name);
            return;
        }
    }
}

int
glsl_parse_shader(GLSL_ARENA *arena, const char *src, int is_fragment, GLSL_PARSE_UNIT *out)
{
    memset(out, 0, sizeof(*out));
    if (!src || !src[0])
    {
        snprintf(out->error, sizeof(out->error), "empty GLSL source");
        out->failed = 1;
        return 0;
    }
    char *expanded = pp_run(src, out);
    if (!expanded)
    {
        if (!out->failed)
            snprintf(out->error, sizeof(out->error), "preprocessor out of memory");
        out->failed = 1;
        return 0;
    }

    PARSER p;
    memset(&p, 0, sizeof(p));
    p.arena = arena;
    p.unit = out;
    p.src = expanded;
    p.cur = expanded;
    p.line = 1u;
    p.is_fragment = is_fragment;
    if (setjmp(p.allocation_failed))
    {
        free(expanded);
        return 0;
    }
    advance(&p);

    AST_NODE *unit = ast_new(&p, AST_UNIT);
    int has_main = 0;
    while (!out->failed && p.tok.kind != TOK_EOF)
    {
        AST_NODE *d = parse_top_decl(&p);
        if (!d || out->failed)
            continue;
        if (d->kind == AST_FUNC_DEF && strcmp(d->u.func_def.name, "main") == 0)
        {
            const GLSL_TYPE *ret = &d->u.func_def.ret_type;
            if (ret->base != GLSL_BT_VOID || ret->array_len || ret->is_unsized_array ||
                d->u.func_def.param_count != 0u)
                parse_err(&p, "main must return void and take no parameters");
            else if (d->u.func_def.body)
            {
                if (has_main)
                    parse_err(&p, "multiple definitions of main in one shader stage");
                has_main = 1;
            }
        }
        else if (d->kind == AST_FUNC_DEF)
            validate_function_declaration(&p, &unit->u.unit.decls, d);
        ast_list_push(&p, &unit->u.unit.decls, d);
    }
    out->root = unit;
    free(expanded);
    return !out->failed;
}

int
GlslGcnValidateShaderSyntax(const char *Source, int IsFragment, char *ErrorLog, size_t ErrorLogSize)
{
    GLSL_ARENA arena = {0};
    GLSL_PARSE_UNIT *unit = (GLSL_PARSE_UNIT *)malloc(sizeof(*unit));
    if (!unit)
    {
        snprintf(ErrorLog, ErrorLogSize, "GLSL parser out of memory");
        return 0;
    }

    int ok = glsl_parse_shader(&arena, Source, IsFragment, unit);
    snprintf(ErrorLog, ErrorLogSize, "%s", unit->error);
    glsl_arena_free(&arena);
    free(unit);
    return ok;
}
