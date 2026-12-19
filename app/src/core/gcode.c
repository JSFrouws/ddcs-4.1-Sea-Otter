#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "gcode.h"
#include "settings.h"

#define TOL 0.005
#define VACANT NAN

static const char AXL[NAXES] = { 'X', 'Y', 'Z', 'A' };
#define W(c) ((c) - 'A')

void gc_begin(gc_t *g, const char *text, size_t len, const double mpos[NAXES])
{
	memset(g, 0, sizeof *g);
	g->text = text; g->len = len;
	g->absolute = true; g->plane = 17; g->wcs = WD.active; g->motion = 0;
	g->retract_r = false;
	g->default_feed = SET.default_feed; g->feed = SET.default_feed;
	g->feedmode = 94; g->ccomp = 40; g->tlo_code = 49;
	g->path_tol = -1;
	memcpy(g->pos, mpos, sizeof g->pos);
	g->line = -1;
	g->force_wcs = -1;
	g->prog_no = -1; g->seq_no = -1;
	g->mc_line = -1; g->mc_last = -1;
	for (int a = 0; a < NAXES; a++) g->sc[a] = 1;
	for (int i = 0; i < NWCS; i++) memcpy(g->wcs_off[i], WD.wcs[i].off, sizeof g->wcs_off[i]);
	for (int i = 0; i < NTOOLS; i++) { g->tl_len[i] = WD.tool[i].len; g->tl_dia[i] = WD.tool[i].dia; }
	for (int l = 0; l <= GC_DEPTH; l++) for (int i = 0; i < 33; i++) g->loc[l][i] = VACANT;
	for (int i = 0; i < 100; i++) g->com[i] = VACANT;
	for (int i = 0; i < 500; i++) g->keep[i] = VACANT;
}

/* ---- messages ---- */

static int fail(gc_t *g, const char *fmt, ...)
{
	if (!g->bad) {
		va_list ap; va_start(ap, fmt);
		vsnprintf(g->err, sizeof g->err, fmt, ap);
		va_end(ap);
	}
	g->bad = true;
	return -1;
}

/* every distinct warning once: "first; line 9: second", then a count */
static void warnf(gc_t *g, const char *fmt, ...)
{
	char m[96];
	va_list ap; va_start(ap, fmt);
	vsnprintf(m, sizeof m, fmt, ap);
	va_end(ap);
	if (strstr(g->warn, m)) return;
	if (!g->warn[0]) { snprintf(g->warn, sizeof g->warn, "%s", m); g->warn_line = g->line; return; }
	size_t n = strlen(g->warn);
	if (n + strlen(m) + 16 < sizeof g->warn) snprintf(g->warn + n, sizeof g->warn - n, "; line %d: %s", g->line + 1, m);
	else g->warn_more++;
}

/* ---- source lines and jumps ---- */

static int read_line(gc_t *g, char *buf, size_t n)
{
	if (g->cur >= g->len) return 0;
	size_t i = 0;
	/* a line longer than the buffer: what does not fit is dropped only when it is comment
	 * (after a ; or inside ( )) - dropped words would cut a different part without a word
	 * of warning (issue #3), so those refuse the load */
	int depth = 0; bool semi = false;
	g->cut = false;
	while (g->cur < g->len && g->text[g->cur] != '\n') {
		char c = g->text[g->cur];
		if (i + 1 < n) buf[i++] = c;
		else if (!semi && !depth && c != '\r' && c != ' ' && c != '\t' && c != '(') g->cut = true;
		if (!semi) {
			if (c == ';' && !depth) semi = true;
			else if (c == '(') depth++;
			else if (c == ')' && depth) depth--;
		}
		g->cur++;
	}
	if (g->cur < g->len) g->cur++;
	buf[i] = 0;
	g->line++;
	return 1;
}

static size_t line_after(const gc_t *g, size_t off)
{
	while (off < g->len && g->text[off] != '\n') off++;
	return off < g->len ? off + 1 : off;
}

static int jump(gc_t *g, size_t off, int line)
{
	g->flow = true;
	if (++g->jumps > GC_MAX_JUMPS) return fail(g, "more than %d jumps - endless loop?", GC_MAX_JUMPS);
	g->cur = off; g->line = line - 1;
	return 0;
}

/* the line that starts with O<num> (also ":<num>") or N<num>, after an optional '/' */
static bool find_label(gc_t *g, char letter, int num, size_t *off, int *line)
{
	for (int i = 0; i < g->nlbl; i++)
		if (g->lbl[i].letter == letter && g->lbl[i].num == num) { *off = g->lbl[i].off; *line = g->lbl[i].line; return true; }
	size_t i = 0; int ln = 0;
	while (i < g->len) {
		const char *p = g->text + i, *e = g->text + g->len;
		while (p < e && (*p == ' ' || *p == '\t' || *p == '/')) p++;
		char c = p < e ? (char)toupper((unsigned char)*p) : 0;
		if (c == ':' && letter == 'O') c = 'O';
		if (c == letter) {
			p++;
			while (p < e && *p == ' ') p++;
			long n = 0; int nd = 0;
			while (p < e && isdigit((unsigned char)*p) && nd < 9) { n = n * 10 + (*p++ - '0'); nd++; }
			if (nd && n == num && !(p < e && (*p == '.' || isdigit((unsigned char)*p)))) {
				int k = g->nlbl < 16 ? g->nlbl++ : (int)(g->jumps % 16);
				g->lbl[k].letter = letter; g->lbl[k].num = num; g->lbl[k].off = i; g->lbl[k].line = ln;
				*off = i; *line = ln;
				return true;
			}
		}
		i = line_after(g, i); ln++;
	}
	return false;
}

/* M2 / M30 anywhere after the current position (outside comments) */
static bool rest_has_end(const gc_t *g)
{
	int depth = 0;
	for (size_t i = g->cur; i < g->len; i++) {
		char c = g->text[i];
		if (c == '\n') { depth = 0; continue; }
		if (c == '(') depth++;
		if (c == ')' && depth) { depth--; continue; }
		if (depth) continue;
		if (c == ';') { while (i < g->len && g->text[i] != '\n') i++; continue; }
		if (c == 'M' || c == 'm') {
			size_t j = i + 1;
			while (j < g->len && g->text[j] == ' ') j++;
			while (j < g->len && g->text[j] == '0') j++;
			bool two = j < g->len && g->text[j] == '2', thirty = j + 1 < g->len && g->text[j] == '3' && g->text[j + 1] == '0';
			size_t k = j + (two ? 1 : thirty ? 2 : 0);
			if ((two || thirty) && !(k < g->len && (isdigit((unsigned char)g->text[k]) || g->text[k] == '.'))) return true;
		}
	}
	return false;
}

/* ---- macro variables ---- */

static double inch(const gc_t *g) { return g->inches ? 25.4 : 1; }
static int wcs_idx(const gc_t *g) { return g->force_wcs >= 0 ? g->force_wcs : g->wcs; }
/* machine = program value + off(a): the work offset, G52, G92 and (Z) the tool length */
static double off(const gc_t *g, int a)
{
	double o = g->wcs_off[wcs_idx(g)][a];
	return g->shift ? o + g->g52[a] + g->g92[a] + (a == AX_Z ? g->tlo : 0) : o;   /* soft-float: skip the zeros */
}
static void reshift(gc_t *g)
{
	g->shift = g->tlo != 0;
	for (int a = 0; a < NAXES; a++) g->shift |= g->g52[a] != 0 || g->g92[a] != 0;
}
static double unit(const gc_t *g, int a) { return a == AX_A ? 1 : inch(g); }

/* G4 P and the cycles' P in seconds (Settings > G-code). The original DDCS software and
 * Fanuc read P as milliseconds, LinuxCNC / Grbl as seconds: read the wrong way a dwell is a
 * thousand times off without any error (issue #3). Automatic: a whole number of 100 or more
 * is milliseconds - nobody programs a 100 s dwell, and a Fanuc dwell under 100 ms read as
 * seconds only waits longer. */
static double dwell_s(double p)
{
	if (SET.gc_dwell_ms == 1) return p * 0.001;
	if (SET.gc_dwell_ms == 2 && p >= 100 && p == floor(p)) return p * 0.001;
	return p;
}

static double getvar(gc_t *g, int n)
{
	if (n == 0) return VACANT;
	if (n >= 1 && n <= 33) return g->loc[g->lvl][n - 1];
	if (n >= 100 && n <= 199) return g->com[n - 100];
	if (n >= 500 && n <= 999) {
		if (!g->keep_warned) { g->keep_warned = true; warnf(g, "#500-#999 start vacant (not kept between runs)"); }
		return g->keep[n - 500];
	}
	if (n >= 2001 && n <= 2000 + NTOOLS) return g->tl_len[n - 2001] / inch(g);
	if (n >= 2401 && n <= 2400 + NTOOLS) return g->tl_dia[n - 2401] / 2 / inch(g);
	if (n == 3001 || n == 3002 || n == 3901 || n == 3902) return 0;
	if (n >= 4001 && n <= 4130) {
		switch (n) {
		case 4001: return g->cycle ? g->cycle : g->motion;
		case 4002: return g->plane;
		case 4003: return g->absolute ? 90 : 91;
		case 4005: return g->feedmode;
		case 4006: return g->inches ? 20 : 21;
		case 4007: return g->ccomp;
		case 4008: return g->tlo_code;
		case 4009: return g->cycle ? g->cycle : 80;
		case 4010: return g->retract_r ? 99 : 98;
		case 4012: return 67;
		case 4013: return 97;
		case 4014: return 54 + wcs_idx(g);
		case 4015: return g->exact ? 61 : 64;
		case 4011: return g->sc[AX_X] != 1 || g->sc[AX_Y] != 1 || g->sc[AX_Z] != 1 ? 51 : 50;
		case 4016: return g->rot_deg != 0 ? 68 : 69;
		case 4017: return g->polar ? 16 : 15;
		case 4109: return g->feedmode == 93 ? g->invf : g->feedmode == 95 ? g->feed_rev / inch(g) : g->feed / inch(g);
		case 4111: return 0;
		case 4114: return g->seq_no;
		case 4115: return g->prog_no;
		case 4119: return g->rpm;
		case 4120: return g->tool;
		}
	}
	if (n >= 5001 && n <= 5004) return (g->pos[n - 5001] - off(g, n - 5001)) / unit(g, n - 5001);
	if (n >= 5021 && n <= 5024) return g->pos[n - 5021] / unit(g, n - 5021);
	if (n >= 5041 && n <= 5044) return (g->pos[n - 5041] - off(g, n - 5041)) / unit(g, n - 5041);
	if (n == 5083) return g->tlo / inch(g);
	if (n >= 5061 && n <= 5064) return g->probed ? (g->probe_at[n - 5061] - off(g, n - 5061)) / unit(g, n - 5061) : VACANT;
	if (n == 5070) return g->probed ? g->probe_ok : VACANT;
	if (n >= 5201 && n <= 5204) return 0;
	if (n >= 5221 && n < 5221 + 20 * NWCS && (n - 5221) % 20 < NAXES) {
		int w = (n - 5221) / 20, a = (n - 5221) % 20;
		return g->wcs_off[w][a] / unit(g, a);
	}
	if (n >= 1300 && n <= 1999) fail(g, "#%d not supported (a stock DDCS system variable: docs/stock-compatibility.md)", n);
	else fail(g, "#%d not supported", n);
	return 0;
}

static void gc_pause(gc_t *g, int kind);

static void setvar(gc_t *g, int n, double v)
{
	if (n >= 1 && n <= 33) g->loc[g->lvl][n - 1] = v;
	else if (n >= 100 && n <= 199) g->com[n - 100] = v;
	else if (n >= 500 && n <= 999) g->keep[n - 500] = v;
	else if (n >= 2001 && n <= 2000 + NTOOLS) { g->tl_len[n - 2001] = v * inch(g); if (g->apply_g10) WD.tool[n - 2001].len = g->tl_len[n - 2001]; }
	else if (n == 3000) fail(g, "alarm #3000=%g%s%s", isnan(v) ? 0 : v, g->cmt[0] ? ": " : "", g->cmt);
	else if (n == 3006) { if (g->emit_now) gc_pause(g, PAUSE_M0); if (g->cmt[0]) warnf(g, "#3006 stop: %s", g->cmt); }
	else if ((n >= 3001 && n <= 3004) || n == 3901 || n == 3902) { /* timers, single block / hold suppression, part counts */ }
	else if (n >= 5221 && n < 5221 + 20 * NWCS && (n - 5221) % 20 < NAXES) {
		int w = (n - 5221) / 20, a = (n - 5221) % 20;
		g->wcs_off[w][a] = v * unit(g, a);
		if (g->apply_g10) WD.wcs[w].off[a] = g->wcs_off[w][a];
	} else if (n >= 34 && n <= 99) fail(g, "#%d cannot be written (variables: #1-#33, #100-#199, #500-#999)", n);
	else if (n >= 1300 && n <= 1999) fail(g, "#%d cannot be written (a stock DDCS system variable)", n);
	else fail(g, "#%d cannot be written", n);
}

/* ---- expressions: [ ] grouping, + - * / MOD, EQ NE GT GE LT LE, AND OR XOR, functions ---- */

static double nz(double v) { return isnan(v) ? 0 : v; }
static void ws(const char **pp) { while (**pp == ' ' || **pp == '\t' || **pp == '\r') (*pp)++; }
static bool kw(const char **pp, const char *k)
{
	const char *p = *pp; ws(&p);
	size_t n = strlen(k);
	if (strncasecmp(p, k, n)) return false;
	*pp = p + n;
	return true;
}

/* digits [. digits], no sign or exponent. Up to 15 significant digits it is exact: an integer
 * mantissa divided by an exact power of ten is correctly rounded - and cheap on the
 * controller's soft-float CPU (strtod made a 64 000-line load ~25 % slower) */
static bool number(const char **pp, double *v)
{
	static const double P10[] = { 1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15 };
	const char *p = *pp, *s = p;
	unsigned long long m = 0;
	int sig = 0, frac = 0;
	bool dot = false, any = false, exact = true;
	for (;; p++) {
		if (*p >= '0' && *p <= '9') {
			any = true;
			if (sig < 15) { m = m * 10 + (unsigned)(*p - '0'); if (m) sig++; if (dot) frac++; }
			else exact = false;
		} else if (*p == '.' && !dot) dot = true;
		else break;
	}
	if (!any) return false;
	*pp = p;
	if (exact && frac <= 15) { *v = (double)m / P10[frac]; return true; }
	char b[64]; size_t n = 0;
	for (const char *q = s; q < p && n + 1 < sizeof b; q++) b[n++] = *q;
	b[n] = 0;
	*v = strtod(b, NULL);
	return true;
}

static double expr(gc_t *g, const char **pp);
#define D2R (M_PI / 180)

static double bracket(gc_t *g, const char **pp, double *second)
{
	ws(pp);
	if (**pp != '[') { fail(g, "'[' expected"); return 0; }
	(*pp)++;
	double v = expr(g, pp);
	ws(pp);
	if (second && **pp == ',') { (*pp)++; *second = expr(g, pp); ws(pp); }
	if (**pp != ']') { fail(g, "']' expected"); return 0; }
	(*pp)++;
	return v;
}

static double primary(gc_t *g, const char **pp)
{
	ws(pp);
	const char *p = *pp;
	double v;
	if (*p == '[') return bracket(g, pp, NULL);
	if (*p == '#') {
		(*pp)++;
		double i = primary(g, pp);
		if (g->bad) return 0;
		if (isnan(i) || i < 0 || i > 99999) { fail(g, "bad variable number"); return 0; }
		return getvar(g, (int)lround(i));
	}
	if (*p == '-') { (*pp)++; v = primary(g, pp); return isnan(v) ? v : -v; }
	if (*p == '+') { (*pp)++; return primary(g, pp); }
	if (number(pp, &v)) return v;
	static const char *const F[] = { "ASIN", "ACOS", "ATAN", "ATN", "SIN", "COS", "TAN", "SQRT", "SQR", "ABS",
		"ROUND", "RND", "FIX", "FUP", "LN", "EXP", "POW", "BIN", "BCD", "ADP", NULL };
	for (int f = 0; F[f]; f++) {
		const char *q = *pp;
		if (!kw(&q, F[f])) continue;
		const char *r = q; ws(&r);
		if (*r != '[') continue;
		*pp = q;
		double b = NAN, a = nz(bracket(g, pp, &b));
		if (g->bad) return 0;
		const char *s = F[f];
		if (!strcmp(s, "ATAN") || !strcmp(s, "ATN")) {
			const char *t = *pp; ws(&t);
			if (isnan(b) && *t == '/' ) { const char *u = t + 1; ws(&u); if (*u == '[') { *pp = u; b = bracket(g, pp, NULL); } }
			double r2 = isnan(b) ? atan(a) / D2R : atan2(a, nz(b)) / D2R;
			return isnan(b) ? r2 : (r2 < 0 ? r2 + 360 : r2);
		}
		if (!strcmp(s, "SIN")) return sin(a * D2R);
		if (!strcmp(s, "COS")) return cos(a * D2R);
		if (!strcmp(s, "TAN")) return tan(a * D2R);
		if (!strcmp(s, "ASIN")) return asin(CLAMP(a, -1.0, 1.0)) / D2R;
		if (!strcmp(s, "ACOS")) return acos(CLAMP(a, -1.0, 1.0)) / D2R;
		if (!strcmp(s, "SQRT") || !strcmp(s, "SQR")) { if (a < 0) { fail(g, "SQRT of a negative number"); return 0; } return sqrt(a); }
		if (!strcmp(s, "ABS")) return fabs(a);
		if (!strcmp(s, "ROUND") || !strcmp(s, "RND")) return round(a);
		if (!strcmp(s, "FIX")) return floor(a);
		if (!strcmp(s, "FUP")) return ceil(a);
		if (!strcmp(s, "LN")) { if (a <= 0) { fail(g, "LN of a number <= 0"); return 0; } return log(a); }
		if (!strcmp(s, "EXP")) return exp(a);
		if (!strcmp(s, "POW")) return pow(a, nz(b));
		if (!strcmp(s, "ADP")) return a;
		if (!strcmp(s, "BIN")) { long x = lround(a), r2 = 0, m = 1; while (x) { r2 += (x & 15) * m; x >>= 4; m *= 10; } return (double)r2; }
		if (!strcmp(s, "BCD")) { long x = lround(a), r2 = 0, m = 0; while (x) { r2 |= (x % 10) << m; x /= 10; m += 4; } return (double)r2; }
	}
	if (!*p) fail(g, "value expected");
	else fail(g, "unexpected '%.8s'", p);
	return 0;
}

static double mul(gc_t *g, const char **pp)
{
	double v = primary(g, pp);
	while (!g->bad) {
		ws(pp);
		if (**pp == '*') { (*pp)++; v = nz(v) * nz(primary(g, pp)); }
		else if (**pp == '/') {
			(*pp)++;
			double d = nz(primary(g, pp));
			if (d == 0) { fail(g, "division by zero"); return 0; }
			v = nz(v) / d;
		} else if (kw(pp, "MOD")) {
			double d = nz(primary(g, pp));
			if (d == 0) { fail(g, "MOD by zero"); return 0; }
			v = fmod(nz(v), d);
		} else break;
	}
	return v;
}

static double add(gc_t *g, const char **pp)
{
	double v = mul(g, pp);
	while (!g->bad) {
		ws(pp);
		if (**pp == '+') { (*pp)++; v = nz(v) + nz(mul(g, pp)); }
		else if (**pp == '-') { (*pp)++; v = nz(v) - nz(mul(g, pp)); }
		else break;
	}
	return v;
}

static double cmp(gc_t *g, const char **pp)
{
	double a = add(g, pp);
	static const char *const OPS[] = { "EQ", "NE", "GT", "GE", "LT", "LE" };
	for (int o = 0; o < 6 && !g->bad; o++) {
		if (!kw(pp, OPS[o])) continue;
		double b = add(g, pp);
		if (o < 2) {                                            /* vacant is only equal to vacant */
			bool eq = isnan(a) || isnan(b) ? isnan(a) && isnan(b) : fabs(a - b) < 1e-9;
			return (o == 0) == eq;
		}
		a = nz(a); b = nz(b);
		return o == 2 ? a > b : o == 3 ? a >= b : o == 4 ? a < b : a <= b;
	}
	return a;
}

static double land(gc_t *g, const char **pp)
{
	double v = cmp(g, pp);
	while (!g->bad && kw(pp, "AND")) v = (double)(lround(nz(v)) & lround(nz(cmp(g, pp))));
	return v;
}

static double expr(gc_t *g, const char **pp)
{
	double v = land(g, pp);
	while (!g->bad) {
		if (kw(pp, "OR")) v = (double)(lround(nz(v)) | lround(nz(land(g, pp))));
		else if (kw(pp, "XOR")) v = (double)(lround(nz(v)) ^ lround(nz(land(g, pp))));
		else break;
	}
	return v;
}

/* #n = expr (do = false: parsed, not stored) */
static void assign(gc_t *g, const char **pp, bool doit)
{
	ws(pp);
	if (**pp != '#') { fail(g, "'#' expected"); return; }
	(*pp)++;
	double i = primary(g, pp);
	ws(pp);
	if (g->bad) return;
	if (**pp != '=') { fail(g, "'=' expected after #%g", i); return; }
	(*pp)++;
	double v = expr(g, pp);
	ws(pp);
	if (g->bad) return;
	if (**pp) { fail(g, "unexpected '%.8s'", *pp); return; }
	if (isnan(i) || i < 1 || i > 99999) { fail(g, "bad variable number"); return; }
	if (doit) setvar(g, (int)lround(i), v);
}

/* ---- block parsing ---- */

typedef struct {
	double v[26]; bool has[26];
	int g[16], ng, m[8], nm;
	int nwords;                     /* words other than N and O */
	bool skip, pct, stmt;
	int jump;                       /* GOTO: the N to go to, -1 none */
	int while_m, end_m; bool while_ok;
} words_t;

static int parse(gc_t *g, char *s, words_t *w)
{
	memset(w, 0, sizeof *w);
	w->jump = -1;
	g->bad = false;
	g->cmt[0] = 0;
	int depth = 0; size_t cn = 0;
	for (char *p = s; *p; p++) {                 /* blank out comments, keep the first for #3000 */
		if (*p == ';' && !depth) { *p = 0; break; }
		if (*p == '(') { if (!depth++) { *p = ' '; continue; } }
		if (depth) {
			if (*p == ')') depth--;
			else if (cn + 1 < sizeof g->cmt && g->cmt[cn] == 0 && (cn || *p != ' ')) { g->cmt[cn++] = *p; g->cmt[cn] = 0; }
			*p = ' ';
		}
	}
	/* a program can choose G41/G42 compensation for itself (the panel's Custom moves do):
	 * a comment "(cutter comp: compensate)" before the G41/G42 */
	if (g->cmt[0] && !strcasecmp(g->cmt, "cutter comp: compensate")) g->cc_force = true;
	const char *p = s;
	ws(&p);
	if (*p == '/') {                              /* block delete */
		if (SET.gc_block_delete) { w->skip = true; return 0; }
		p++;
	}
	{
		const char *q = p;
		while (*q == '%' || isspace((unsigned char)*q)) q++;
		if (!*q && strchr(p, '%')) { w->pct = true; return 0; }
	}
	while (*p) {
		while (*p && (isspace((unsigned char)*p) || *p == '%')) p++;
		if (!*p) break;
		if (*p == '#') { assign(g, &p, true); if (g->bad) return -1; w->stmt = true; break; }
		int L = toupper((unsigned char)*p);
		if (L == ':') L = 'O';
		if (isalpha(L) && isalpha((unsigned char)p[1])) {          /* a keyword */
			w->stmt = true;
			if (kw(&p, "IF")) {
				ws(&p);
				if (*p != '[') return fail(g, "IF needs [ ]: IF [#1 EQ 0] GOTO 1 (the stock DDCS form IF #1==0 GOTO 1 is not read)");
				double c = bracket(g, &p, NULL);
				if (g->bad) return -1;
				if (kw(&p, "GOTO")) {
					double n = primary(g, &p);
					if (g->bad) return -1;
					if (nz(c) != 0) w->jump = (int)lround(nz(n));
				} else if (kw(&p, "THEN")) {
					assign(g, &p, nz(c) != 0);
					if (g->bad) return -1;
					break;
				} else return fail(g, "IF [...] needs GOTO or THEN");
			} else if (kw(&p, "GOTO")) {
				double n = primary(g, &p);
				if (g->bad) return -1;
				w->jump = (int)lround(nz(n));
			} else if (kw(&p, "WHILE")) {
				double c = bracket(g, &p, NULL);
				if (g->bad) return -1;
				if (!kw(&p, "DO")) return fail(g, "WHILE [...] needs DO1-DO3");
				double m = primary(g, &p);
				if (g->bad) return -1;
				w->while_m = (int)lround(nz(m)); w->while_ok = nz(c) != 0;
				if (w->while_m < 1 || w->while_m > 3) return fail(g, "DO%d: only DO1-DO3", w->while_m);
			} else if (kw(&p, "END")) {
				double m = primary(g, &p);
				if (g->bad) return -1;
				w->end_m = (int)lround(nz(m));
				if (w->end_m < 1 || w->end_m > 3) return fail(g, "END%d: only END1-END3", w->end_m);
			} else if (L == 'O') return fail(g, "LinuxCNC o-word subroutines are not supported (use O/M98/M99)");
			else if (kw(&p, "MARCODIALOG") || kw(&p, "MACRODIALOG")) return fail(g, "MarcoDialog (stock DDCS operator dialog) is not supported");
			else return fail(g, "unexpected '%.8s'", p);
			continue;
		}
		if (strchr("+-*/=<>!", *p)) return fail(g, "unexpected '%c': arithmetic in a word needs [ ], as in X[#1+#2]", *p);
		if (L < 'A' || L > 'Z') return fail(g, "unexpected '%c'", *p);
		p++;
		ws(&p);
		if (!(isdigit((unsigned char)*p) || *p == '.' || *p == '-' || *p == '+' || *p == '#' || *p == '[')) return fail(g, "%c without a number", L);
		double v = primary(g, &p);
		if (g->bad) return -1;
		if (isnan(v)) continue;                   /* a vacant variable: the word is left out (Fanuc) */
		if (L == 'G') { if (w->ng < 16) w->g[w->ng++] = (int)lround(v * 10); }
		else if (L == 'M') { if (w->nm < 8) w->m[w->nm++] = (int)lround(v); }
		else { w->v[L - 'A'] = v; w->has[L - 'A'] = true; }
		if (L != 'N' && L != 'O') w->nwords++;
	}
	return 0;
}

static bool hasm(const words_t *w, int code) { for (int i = 0; i < w->nm; i++) if (w->m[i] == code) return true; return false; }

/* ---- output ---- */

static gc_op_t *push(gc_t *g, op_kind_t k)
{
	gc_op_t *o = &g->q[g->qn++];
	if (g->cc_in_exec && (g->cc_pend || g->cc_qn > g->cc_qi)) {
		/* cutter comp: a move is waiting for its corner, or compensated output is queued -
		 * this op must come after it (an M5 must not stop the spindle before the last cut) */
		g->qn--;
		gc_ccel_t *h = NULL;
		if (g->cc_pend && g->cc_hn < 16) h = &g->cc_hold[g->cc_hn++];
		else if (!g->cc_pend && g->cc_qn < 24) h = &g->cc_q[g->cc_qn++];
		if (h) { memset(h, 0, sizeof *h); h->kind = 2; o = &h->op; }
		else { g->qn++; if (!g->bad) { snprintf(g->err, sizeof g->err, "cutter comp: too many blocks without X/Y moves"); g->bad = true; } }
	}
	memset(o, 0, sizeof *o);
	o->kind = k; o->line = g->line; o->feed = g->bfeed;
	o->tol = g->exact ? 0.0f : (float)g->path_tol;
	memcpy(o->end, g->pos, sizeof o->end);
	return o;
}

static void gc_pause(gc_t *g, int kind) { push(g, OP_PAUSE)->ival = kind; }

static void line_to(gc_t *g, const double t[NAXES], bool rapid)
{
	gc_op_t *o = push(g, OP_LINE);
	o->rapid = rapid;
	memcpy(o->end, t, sizeof o->end);
	memcpy(g->pos, t, sizeof g->pos);
}

static void move(gc_t *g, const double t[NAXES], bool rapid, bool emit)
{
	if (emit) line_to(g, t, rapid); else memcpy(g->pos, t, sizeof g->pos);
}

static bool axis_word(const words_t *w, int a) { return w->has[AXL[a] - 'A']; }
static bool any_axis_word(const words_t *w) { for (int a = 0; a < NAXES; a++) if (axis_word(w, a)) return true; return false; }

/* ---- coordinate transforms (work frame): mirror, then scale, then rotate ---- */

static void plane_axes(int plane, int *a0, int *a1, int *a2)
{
	*a0 = plane == 17 ? AX_X : plane == 18 ? AX_Z : AX_Y;
	*a1 = plane == 17 ? AX_Y : plane == 18 ? AX_X : AX_Z;
	if (a2) *a2 = plane == 17 ? AX_Z : plane == 18 ? AX_Y : AX_X;
}

static void xf_update(gc_t *g)
{
	g->xf = g->rot_deg != 0;
	for (int a = 0; a < NAXES; a++) g->xf |= g->mir[a] || g->sc[a] != 1;
}

static void xf_fwd(const gc_t *g, double p[NAXES])
{
	for (int a = 0; a < NAXES; a++) {
		if (g->mir[a]) p[a] = 2 * g->mir_c[a] - p[a];
		if (g->sc[a] != 1) p[a] = g->sc_c[a] + g->sc[a] * (p[a] - g->sc_c[a]);
	}
	if (g->rot_deg != 0) {
		double r = g->rot_deg * M_PI / 180, cs = cos(r), sn = sin(r);
		double d0 = p[g->rot_a0] - g->rot_c0, d1 = p[g->rot_a1] - g->rot_c1;
		p[g->rot_a0] = g->rot_c0 + cs * d0 - sn * d1;
		p[g->rot_a1] = g->rot_c1 + sn * d0 + cs * d1;
	}
}

static void xf_inv(const gc_t *g, double p[NAXES])
{
	if (g->rot_deg != 0) {
		double r = g->rot_deg * M_PI / 180, cs = cos(r), sn = sin(r);
		double d0 = p[g->rot_a0] - g->rot_c0, d1 = p[g->rot_a1] - g->rot_c1;
		p[g->rot_a0] = g->rot_c0 + cs * d0 + sn * d1;
		p[g->rot_a1] = g->rot_c1 - sn * d0 + cs * d1;
	}
	for (int a = 0; a < NAXES; a++) {
		if (g->sc[a] != 1) p[a] = g->sc_c[a] + (p[a] - g->sc_c[a]) / g->sc[a];
		if (g->mir[a]) p[a] = 2 * g->mir_c[a] - p[a];
	}
}

/* the current position in program coordinates (work frame, before the transforms) */
static void prog_pos(const gc_t *g, double p[NAXES])
{
	for (int a = 0; a < NAXES; a++) p[a] = (g->pos[a] - off(g, a));
	if (g->xf) xf_inv(g, p);
}

/* target in machine coordinates for this block; -1 = error */
static int target(gc_t *g, const words_t *w, bool g53, double t[NAXES])
{
	if (g53 || (!g->xf && !g->polar)) {
		for (int a = 0; a < NAXES; a++) {
			t[a] = g->pos[a];
			if (!axis_word(w, a)) continue;
			g->named |= (uint8_t)(1 << a);
			double v = w->v[AXL[a] - 'A'] * unit(g, a);
			if (g53) t[a] = v;
			else if (g->absolute) t[a] = v + off(g, a);
			else t[a] = g->pos[a] + v;
		}
		return 0;
	}
	double cur[NAXES], p[NAXES];
	prog_pos(g, cur);
	memcpy(p, cur, sizeof p);
	int a0, a1;
	plane_axes(g->plane, &a0, &a1, NULL);
	bool moved = false;
	for (int a = 0; a < NAXES; a++) {
		if (!axis_word(w, a)) continue;
		moved = true;
		g->named |= (uint8_t)(1 << a);
		double v = w->v[AXL[a] - 'A'] * unit(g, a);
		if (g->polar && (a == a0 || a == a1)) {               /* G16: first plane word = radius, second = angle */
			if (!g->absolute) return fail(g, "G16 polar coordinates in G91 not supported");
			if (a == a0) g->pol_r = v; else g->pol_a = w->v[AXL[a] - 'A'];
			continue;
		}
		p[a] = g->absolute ? v : cur[a] + v;
	}
	if (g->polar && (axis_word(w, a0) || axis_word(w, a1))) {
		p[a0] = g->pol_r * cos(g->pol_a * M_PI / 180);
		p[a1] = g->pol_r * sin(g->pol_a * M_PI / 180);
	}
	if (!moved) { memcpy(t, g->pos, sizeof(double) * NAXES); return 0; }
	if (g->xf) xf_fwd(g, p);
	for (int a = 0; a < NAXES; a++) t[a] = axis_word(w, a) || (g->polar && (a == a0 || a == a1)) || g->xf ? p[a] + off(g, a) : g->pos[a];
	return 0;
}

/* the feed of a cutting move of length len (mm/min); -1 = error */
static int move_feed(gc_t *g, const words_t *w, double len)
{
	if (g->feedmode == 94) g->bfeed = g->feed;
	else if (g->feedmode == 95) {
		if (g->rpm <= 0) return fail(g, "G95 feed per revolution needs a spindle speed (S)");
		g->bfeed = g->feed_rev * g->rpm;
	} else {
		if (!w->has[W('F')] || g->invf <= 0) return fail(g, "G93 inverse time needs an F on every feed move");
		g->bfeed = len * g->invf;
	}
	return 0;
}

/* the centre of the arc this block programs (machine X Y of its plane); cw may turn under a mirror */
static int arc_centre(gc_t *g, const words_t *w, const double t[NAXES], bool *cwp, double *c0p, double *c1p)
{
	bool cw = *cwp;
	int a0 = g->plane == 17 ? AX_X : g->plane == 18 ? AX_Z : AX_Y;
	int a1 = g->plane == 17 ? AX_Y : g->plane == 18 ? AX_X : AX_Z;
	int a2 = g->plane == 17 ? AX_Z : g->plane == 18 ? AX_Y : AX_X;
	double k = inch(g);
	double s0 = g->pos[a0], s1 = g->pos[a1], e0 = t[a0], e1 = t[a1], c0, c1;
	if (g->xf || g->polar) {
		/* the centre in program coordinates, then through the transforms like any point; a
		 * mirror (or a negative scale) of one plane axis turns the direction around */
		if (g->polar && !w->has['R' - 'A']) return fail(g, "arcs in G16 polar mode need R");
		if (g->sc[a0] != g->sc[a1] && (g->sc[a0] != 1 || g->sc[a1] != 1) && fabs(g->sc[a0]) != fabs(g->sc[a1]))
			return fail(g, "arc under unequal scaling of %c and %c (an ellipse) not supported", AXL[a0], AXL[a1]);
		if (g->rot_deg != 0 && !((g->rot_a0 == a0 && g->rot_a1 == a1)))
			return fail(g, "arc in G%d with the rotation (G68) in another plane not supported", g->plane);
		double ps[NAXES], pe[NAXES], pc[NAXES];
		prog_pos(g, ps);
		memcpy(pe, t, sizeof pe);
		for (int a = 0; a < NAXES; a++) pe[a] -= off(g, a);
		xf_inv(g, pe);
		memcpy(pc, ps, sizeof pc);
		bool flip = (g->mir[a0] != g->mir[a1]) ^ ((g->sc[a0] < 0) != (g->sc[a1] < 0));
		if (w->has['R' - 'A']) {
			double r = w->v['R' - 'A'] * k, dx = pe[a0] - ps[a0], dy = pe[a1] - ps[a1], d = hypot(dx, dy);
			if (d < 1e-9 || fabs(r) * 2 < d - 1e-6) return fail(g, "arc radius too small");
			double h = sqrt(fmax(0, r * r - d * d / 4)) * ((cw ^ (r < 0)) ? -1 : 1);
			pc[a0] = ps[a0] + dx / 2 - h * dy / d; pc[a1] = ps[a1] + dy / 2 + h * dx / d;
		} else {
			const char ci = g->plane == 17 ? 'I' : g->plane == 18 ? 'K' : 'J';
			const char cj = g->plane == 17 ? 'J' : g->plane == 18 ? 'I' : 'K';
			if (g->arc_abs) {
				if (!w->has[ci - 'A'] || !w->has[cj - 'A']) return fail(g, "G90.1 arc needs both centre words (%c %c)", ci, cj);
				pc[a0] = w->v[ci - 'A'] * k; pc[a1] = w->v[cj - 'A'] * k;
			} else { pc[a0] = ps[a0] + w->v[ci - 'A'] * k; pc[a1] = ps[a1] + w->v[cj - 'A'] * k; }
		}
		xf_fwd(g, pc);
		c0 = pc[a0] + off(g, a0); c1 = pc[a1] + off(g, a1);
		cw ^= flip;
	} else if (w->has['R' - 'A']) {
		double r = w->v['R' - 'A'] * k, dx = e0 - s0, dy = e1 - s1, d = hypot(dx, dy);
		if (d < 1e-9 || fabs(r) * 2 < d - 1e-6) return fail(g, "arc radius too small");
		double h = sqrt(fmax(0, r * r - d * d / 4)) * ((cw ^ (r < 0)) ? -1 : 1);
		c0 = s0 + dx / 2 - h * dy / d; c1 = s1 + dy / 2 + h * dx / d;
	} else {
		const char ci = g->plane == 17 ? 'I' : g->plane == 18 ? 'K' : 'J';
		const char cj = g->plane == 17 ? 'J' : g->plane == 18 ? 'I' : 'K';
		if (g->arc_abs) {                                   /* G90.1: the centre in work coordinates */
			if (!w->has[ci - 'A'] || !w->has[cj - 'A']) return fail(g, "G90.1 arc needs both centre words (%c %c)", ci, cj);
			c0 = w->v[ci - 'A'] * k + off(g, a0); c1 = w->v[cj - 'A'] * k + off(g, a1);
		} else { c0 = s0 + w->v[ci - 'A'] * k; c1 = s1 + w->v[cj - 'A'] * k; }
	}
	*cwp = cw; *c0p = c0; *c1p = c1;
	(void)a2;
	return 0;
}

/* start cutting the arc from the current position to t about (c0, c1). full: -1 = an end within
 * 0.01 mm of the start is a full circle (CAM rounding), 0 = never, 1 = always. w = NULL: the feed
 * (g->bfeed) is already set */
static int arc_begin(gc_t *g, const words_t *w, const double t[NAXES], double c0, double c1, bool cw, int plane, int full)
{
	int a0, a1, a2;
	plane_axes(plane, &a0, &a1, &a2);
	double s0 = g->pos[a0], s1 = g->pos[a1], e0 = t[a0], e1 = t[a1];
	double r = hypot(s0 - c0, s1 - c1);
	if (r < 1e-6) return fail(g, "arc with zero radius");
	if (fabs(hypot(e0 - c0, e1 - c1) - r) > 0.05 + r * 1e-3) return fail(g, "arc end not on the circle");
	double st = atan2(s1 - c1, s0 - c0), en = atan2(e1 - c1, e0 - c0), sw = en - st;
	double eps = full < 0 ? 0.01 / r : full > 0 ? 1e9 : -1e-12;   /* -1: end within 0.01 mm of the start = a full circle, whichever way CAM rounding went */
	if (cw && sw > -eps) sw -= 2 * M_PI;
	if (!cw && sw < eps) sw += 2 * M_PI;
	if (w && move_feed(g, w, hypot(r * sw, t[a2] - g->pos[a2])) < 0) return -1;
	double step = 2 * acos(fmax(-1.0, 1 - TOL / r));
	int n = (int)ceil(fabs(sw) / fmax(step, 1e-3));
	g->arc.on = true; g->arc.n = CLAMP(n, 1, 4000); g->arc.i = 0;
	g->arc.a0 = a0; g->arc.a1 = a1; g->arc.a2 = a2;
	g->arc.c0 = c0; g->arc.c1 = c1; g->arc.r = r; g->arc.start = st; g->arc.sweep = sw;
	g->arc.h0 = g->pos[a2]; g->arc.dh = t[a2] - g->pos[a2];
	g->arc.feed = g->bfeed;
	memcpy(g->arc.end, t, sizeof g->arc.end);
	g->arc.line = g->line;
	g->arc_seq++;
	return 0;
}

static int start_arc(gc_t *g, const words_t *w, const double t[NAXES], bool cw)
{
	double c0, c1;
	if (arc_centre(g, w, t, &cw, &c0, &c1) < 0) return -1;
	return arc_begin(g, w, t, c0, c1, cw, g->plane, -1);
}

static void arc_chord(gc_t *g)
{
	g->arc.i++;
	double t[NAXES];
	memcpy(t, g->arc.end, sizeof t);
	if (g->arc.i < g->arc.n) {
		double f = (double)g->arc.i / g->arc.n, a = g->arc.start + g->arc.sweep * f;
		t[g->arc.a0] = g->arc.c0 + g->arc.r * cos(a);
		t[g->arc.a1] = g->arc.c1 + g->arc.r * sin(a);
		t[g->arc.a2] = g->arc.h0 + g->arc.dh * f;
	} else g->arc.on = false;
	gc_op_t *o = push(g, OP_LINE);
	o->line = g->arc.line; o->arc = g->arc_seq; o->feed = g->arc.feed;
	memcpy(o->end, t, sizeof o->end);
	memcpy(g->pos, t, sizeof g->pos);
	if (!g->arc.on && g->arc.stop) { gc_op_t *d = push(g, OP_DWELL); d->line = g->arc.line; }   /* G9 / G61: exact stop */
}

/* Canned cycles. G81 drill, G82 + dwell, G83 peck (back out to R after each peck), G73 chip
 * break (back off PECK_CLEAR), G85 bore (feed out), G89 bore + dwell, G86 bore (spindle
 * stops at the bottom, rapid out, spindle on again), G76 fine bore (no spindle orientation
 * here: dwell, feed out like G89). Each hole: rapid up to R if below it, rapid XY, rapid to
 * R, cut, then rapid to the return level (G98: the Z the cycle started at, G99: R). K or L
 * repeats the hole, shifted by the X/Y increment in G91. */
#define PECK_CLEAR 0.25          /* mm: G73 back-off, and G83's rapid re-approach stops this short */

static void hole_start(gc_t *g, const double t[NAXES])
{
	double *p = g->hole.p;
	memcpy(p, g->pos, sizeof g->hole.p);
	if (p[AX_Z] < g->cy_r) { p[AX_Z] = g->cy_r; line_to(g, p, true); }
	p[AX_X] = t[AX_X]; p[AX_Y] = t[AX_Y];
	line_to(g, p, true);
	p[AX_Z] = g->cy_r; line_to(g, p, true);
	g->hole.on = true; g->hole.phase = 1; g->hole.n = 0; g->hole.depth = g->cy_r;
	g->hole.ret = g->retract_r ? g->cy_r : fmax(g->cy_init, g->cy_r);
}

/* the next few ops of the hole in progress (at most 4, so the op queue never overflows) */
static void hole_step(gc_t *g)
{
	double *p = g->hole.p, r = g->cy_r, zb = g->cy_z;
	int c = g->cycle;
	if (g->hole.phase == 1) {                                 /* cut down to the next depth */
		bool peck = (c == 73 || c == 83) && g->cy_q > 0;
		double next = peck ? r - ++g->hole.n * g->cy_q : zb;    /* counted, so fine pecks don't drift */
		if (next < zb + 1e-6) next = zb;
		if (c == 83 && g->hole.depth < r - 1e-9) { p[AX_Z] = fmin(r, g->hole.depth + PECK_CLEAR); line_to(g, p, true); }
		p[AX_Z] = next; line_to(g, p, false);
		g->hole.depth = next;
		g->hole.phase = next > zb + 1e-9 ? 3 : 2;
	} else if (g->hole.phase == 3) {                          /* between pecks: clear the chips */
		p[AX_Z] = c == 83 ? r : fmin(r, g->hole.depth + PECK_CLEAR);
		line_to(g, p, true);
		g->hole.phase = 1;
	} else {                                                  /* bottom: dwell, back out */
		if ((c == 82 || c == 89 || c == 76) && g->cy_p > 0) push(g, OP_DWELL)->value = g->cy_p;
		if (c == 85 || c == 89 || c == 76) { p[AX_Z] = r; line_to(g, p, false); }
		if (c == 86 && g->spindle) push(g, OP_SPINDLE)->ival = 0;
		if (p[AX_Z] != g->hole.ret) { p[AX_Z] = g->hole.ret; line_to(g, p, true); }
		if (c == 86 && g->spindle) { gc_op_t *o = push(g, OP_SPINDLE); o->ival = g->spindle; o->value = g->rpm; }
		g->hole.on = false;
		if (g->hole.reps > 0) {                               /* K / L: the next one */
			g->hole.reps--;
			double t[NAXES];
			memcpy(t, g->pos, sizeof t);
			t[AX_X] += g->hole.inc[0]; t[AX_Y] += g->hole.inc[1];
			hole_start(g, t);
		}
	}
}


/* ---- cutter radius compensation: G41 (tool left of the path) / G42 (right), G17 ----
 * One element of lookahead, as LinuxCNC: a programmed line / arc waits until the next one is
 * known, then goes out offset by the radius. Outside corners get an arc about the corner
 * point, inside corners end both offset paths at their intersection. An inside corner the
 * tool cannot reach without cutting back into the part (an offset element that would run
 * backwards) refuses the program, with its line - it never gouges. Entry: the first X/Y move
 * after G41/G42 goes straight to the offset end of that move; exit: after G40 the next move
 * goes straight from the offset point to its programmed end. Everything programmed between
 * two cut moves (M codes, dwells, Z moves) is held and comes out after the first one. */

typedef struct { bool arc; double p[2], d[2], c[2], R; } ccoff_t;

static void cc_tan(const gc_ccel_t *e, bool at_end, double t[2])
{
	if (e->kind == 1) {
		const double *q = at_end ? e->e : e->s;
		double ux = q[0] - e->c0, uy = q[1] - e->c1, l = hypot(ux, uy);
		ux /= l; uy /= l;
		if (e->cw) { t[0] = uy; t[1] = -ux; } else { t[0] = -uy; t[1] = ux; }
	} else {
		double dx = e->e[0] - e->s[0], dy = e->e[1] - e->s[1], l = hypot(dx, dy);
		t[0] = dx / l; t[1] = dy / l;
	}
}

static void cc_nrm(int side, const double t[2], double n[2])
{
	if (side == 41) { n[0] = -t[1]; n[1] = t[0]; } else { n[0] = t[1]; n[1] = -t[0]; }
}

static void cc_offset(const gc_t *g, const gc_ccel_t *e, ccoff_t *o)
{
	double t[2], n[2];
	cc_tan(e, false, t);
	cc_nrm(g->cc, t, n);
	o->arc = e->kind == 1;
	o->p[0] = e->s[0] + g->cc_r * n[0]; o->p[1] = e->s[1] + g->cc_r * n[1];
	o->d[0] = t[0]; o->d[1] = t[1];
	o->c[0] = e->c0; o->c[1] = e->c1;
	o->R = o->arc ? hypot(o->p[0] - e->c0, o->p[1] - e->c1) : 0;
}

/* where the two offset curves cross: up to 2 points */
static int cc_isect(const ccoff_t *a, const ccoff_t *b, double X[2][2])
{
	if (!a->arc && !b->arc) {
		double den = a->d[0] * b->d[1] - a->d[1] * b->d[0];
		if (fabs(den) < 1e-12) return 0;
		double qx = b->p[0] - a->p[0], qy = b->p[1] - a->p[1];
		double u = (qx * b->d[1] - qy * b->d[0]) / den;
		X[0][0] = a->p[0] + u * a->d[0]; X[0][1] = a->p[1] + u * a->d[1];
		return 1;
	}
	if (a->arc && b->arc) {
		double dx = b->c[0] - a->c[0], dy = b->c[1] - a->c[1], d = hypot(dx, dy);
		if (d < 1e-12 || d > a->R + b->R + 1e-9 || d < fabs(a->R - b->R) - 1e-9) return 0;
		double l = (a->R * a->R - b->R * b->R + d * d) / (2 * d), hh = sqrt(fmax(0, a->R * a->R - l * l));
		double mx = a->c[0] + l * dx / d, my = a->c[1] + l * dy / d;
		X[0][0] = mx - hh * dy / d; X[0][1] = my + hh * dx / d;
		X[1][0] = mx + hh * dy / d; X[1][1] = my - hh * dx / d;
		return 2;
	}
	const ccoff_t *L = a->arc ? b : a, *C = a->arc ? a : b;
	double fx = L->p[0] - C->c[0], fy = L->p[1] - C->c[1];
	double B = fx * L->d[0] + fy * L->d[1], CC = fx * fx + fy * fy - C->R * C->R, disc = B * B - CC;
	if (disc < -1e-12) return 0;
	double sq = sqrt(fmax(0, disc));
	for (int i = 0; i < 2; i++) { double u = -B + (i ? sq : -sq); X[i][0] = L->p[0] + u * L->d[0]; X[i][1] = L->p[1] + u * L->d[1]; }
	return 2;
}

/* distance along the offset of element e from its offset start to X (arcs: in its direction) */
static double cc_param(const gc_ccel_t *e, const ccoff_t *o, const double X[2])
{
	if (!o->arc) return (X[0] - o->p[0]) * o->d[0] + (X[1] - o->p[1]) * o->d[1];
	double a0 = atan2(o->p[1] - o->c[1], o->p[0] - o->c[0]), a1 = atan2(X[1] - o->c[1], X[0] - o->c[0]);
	double da = e->cw ? a0 - a1 : a1 - a0;
	while (da < -1e-9) da += 2 * M_PI;
	while (da >= 2 * M_PI - 1e-9) da -= 2 * M_PI;
	return da * o->R;
}

static double cc_len(const gc_ccel_t *e, const ccoff_t *o)
{
	if (!o->arc) return hypot(e->e[0] - e->s[0], e->e[1] - e->s[1]);
	if (e->full) return 2 * M_PI * o->R;
	double a0 = atan2(e->s[1] - e->c1, e->s[0] - e->c0), a1 = atan2(e->e[1] - e->c1, e->e[0] - e->c0);
	double da = e->cw ? a0 - a1 : a1 - a0;
	while (da <= 1e-12) da += 2 * M_PI;
	while (da > 2 * M_PI) da -= 2 * M_PI;
	return da * o->R;
}

static gc_ccel_t *cc_out(gc_t *g)
{
	if (g->cc_qn >= 24) { fail(g, "cutter comp: output queue full"); return NULL; }
	gc_ccel_t *e = &g->cc_q[g->cc_qn++];
	memset(e, 0, sizeof *e);
	return e;
}

/* the waiting element goes out from its compensated start to cend, then what was held */
static int cc_emit_pending(gc_t *g, const double cend[2])
{
	gc_ccel_t *p = &g->cc_p, *o = cc_out(g);
	if (!o) return -1;
	*o = *p;
	memcpy(o->s, g->cc_apos, sizeof o->s);
	o->e[0] = cend[0]; o->e[1] = cend[1];
	if (p->kind == 1) {
		double sw = hypot(cend[0] - g->cc_ps[0], cend[1] - g->cc_ps[1]);
		bool same = sw < 1e-9;
		if (same && !p->full) o->kind = 0;                /* trimmed to nothing */
		else o->full = same && p->full;
		if (!same && p->full) o->full = false;
	}
	memcpy(g->cc_apos, o->e, sizeof g->cc_apos);
	for (int i = 0; i < g->cc_hn; i++) {               /* held: at the compensated end */
		gc_ccel_t *h = cc_out(g);
		if (!h) return -1;
		*h = g->cc_hold[i];
		if (h->kind == 3) { h->e[0] = cend[0]; h->e[1] = cend[1]; memcpy(g->cc_apos, h->e, sizeof g->cc_apos); }
	}
	g->cc_hn = 0;
	g->cc_pend = false;
	return 0;
}

/* comp ends (G40, program end, a side change): the waiting element ends offset at its own end */
static int cc_end(gc_t *g)
{
	if (g->cc_pend) {
		double t[2], n[2], cend[2];
		cc_tan(&g->cc_p, true, t);
		cc_nrm(g->cc, t, n);
		cend[0] = g->cc_p.e[0] + g->cc_r * n[0]; cend[1] = g->cc_p.e[1] + g->cc_r * n[1];
		if (cc_emit_pending(g, cend) < 0) return -1;
	}
	g->cc = 0; g->cc_entry = false;
	return 0;
}

/* the waiting element meets `next` at the programmed point P */
static int cc_join(gc_t *g, const gc_ccel_t *next)
{
	gc_ccel_t *pe = &g->cc_p;
	double tin[2], tout[2], nin[2], nout[2], r = g->cc_r;
	cc_tan(pe, true, tin); cc_tan(next, false, tout);
	cc_nrm(g->cc, tin, nin); cc_nrm(g->cc, tout, nout);
	double P[2] = { pe->e[0], pe->e[1] };
	double Ein[2] = { P[0] + r * nin[0], P[1] + r * nin[1] }, Sout[2] = { P[0] + r * nout[0], P[1] + r * nout[1] };
	double cross = tin[0] * tout[1] - tin[1] * tout[0], dot = tin[0] * tout[0] + tin[1] * tout[1];
	double turn = g->cc == 41 ? cross : -cross;         /* > 0: the tool is on the inside of the turn */
	double cend[2], nstart[2];
	bool corner = false;
	if (hypot(Ein[0] - Sout[0], Ein[1] - Sout[1]) < 1e-6) {
		memcpy(cend, Ein, sizeof cend); memcpy(nstart, Sout, sizeof nstart);
	} else if (turn > 0 || (fabs(cross) < 1e-12 && dot > 0)) {
		ccoff_t a, b;
		cc_offset(g, pe, &a); cc_offset(g, next, &b);
		double X[2][2];
		int nx = cc_isect(&a, &b, X), best = -1;
		double bd = 1e18;
		for (int i = 0; i < nx; i++) { double d = hypot(X[i][0] - P[0], X[i][1] - P[1]); if (d < bd) { bd = d; best = i; } }
		if (best < 0) return fail(g, "cutter comp: no corner for this tool radius (line %d)", next->line + 1);
		double *x = X[best];
		if (g->cc_p_entry) {
			if ((x[0] - g->cc_ps[0]) * tin[0] + (x[1] - g->cc_ps[1]) * tin[1] < -1e-6)
				return fail(g, "cutter comp: entry move too short for the tool radius (line %d)", pe->line + 1);
		} else if (cc_param(pe, &a, x) < cc_param(pe, &a, g->cc_ps) - 1e-6 || cc_param(pe, &a, x) > cc_len(pe, &a) + 1e-6)
			return fail(g, "cutter comp: tool too big for the inside corner, it would gouge (line %d)", pe->line + 1);
		if (cc_param(next, &b, x) > cc_len(next, &b) + 1e-6 || cc_param(next, &b, x) < -1e-6)
			return fail(g, "cutter comp: move too short for the tool radius, it would gouge (line %d)", next->line + 1);
		memcpy(cend, x, sizeof cend); memcpy(nstart, x, sizeof nstart);
	} else {                                              /* outside: round the corner */
		memcpy(cend, Ein, sizeof cend); memcpy(nstart, Sout, sizeof nstart);
		corner = true;
	}
	if (cc_emit_pending(g, cend) < 0) return -1;
	if (corner) {
		gc_ccel_t *c = cc_out(g);
		if (!c) return -1;
		c->kind = 1; c->cw = g->cc == 41; c->c0 = P[0]; c->c1 = P[1];
		memcpy(c->s, g->cc_apos, sizeof c->s);
		memcpy(c->e, g->cc_apos, sizeof c->e);
		c->e[0] = Sout[0]; c->e[1] = Sout[1];
		c->feed = next->feed; c->line = next->line; c->rapid = next->rapid;
		memcpy(g->cc_apos, c->e, sizeof g->cc_apos);
	}
	g->cc_p = *next;
	g->cc_ps[0] = nstart[0]; g->cc_ps[1] = nstart[1];
	g->cc_p_entry = false;
	g->cc_pend = true;
	return 0;
}

/* a programmed element under comp (or the exit move) */
static int cc_add(gc_t *g, const gc_ccel_t *el, bool emit)
{
	bool xy = el->kind == 1 ? true : hypot(el->e[0] - el->s[0], el->e[1] - el->s[1]) > 1e-9;
	if (!xy) {                                            /* Z (or A) only: at the compensated point */
		gc_ccel_t h = *el;
		h.kind = 3;
		if (g->cc_pend) { if (g->cc_hn >= 16) return fail(g, "cutter comp: too many blocks without X/Y moves"); g->cc_hold[g->cc_hn++] = h; return 0; }
		gc_ccel_t *o = cc_out(g);
		if (!o) return -1;
		*o = h; o->e[0] = g->cc_apos[0]; o->e[1] = g->cc_apos[1];
		memcpy(g->cc_apos, o->e, sizeof g->cc_apos);
		return 0;
	}
	if (!g->cc) {                                         /* the exit move after G40: straight there */
		if (el->kind == 1) return fail(g, "the move after G40 must be a line (line %d)", el->line + 1);
		gc_ccel_t *o = cc_out(g);
		if (!o) return -1;
		*o = *el; memcpy(o->s, g->cc_apos, sizeof o->s);
		memcpy(g->cc_apos, o->e, sizeof g->cc_apos);
		return 0;
	}
	if (!g->cc_pend) {                                    /* the entry move */
		if (el->kind == 1) return fail(g, "the first move after G41/G42 must be a line (line %d)", el->line + 1);
		g->cc_p = *el; g->cc_p_entry = true; g->cc_pend = true; g->cc_entry = false;
		g->cc_ps[0] = g->cc_apos[0]; g->cc_ps[1] = g->cc_apos[1];
		(void)emit;
		return 0;
	}
	return cc_join(g, el);
}

/* G41 / G42 / G40 in this block */
static int cc_switch(gc_t *g, const words_t *w, int code, bool emit)
{
	if (code == 40) return g->cc ? cc_end(g) : 0;
	if (g->plane != 17) return fail(g, "cutter comp only in G17 (XY)");
	int d = w->has[W('D')] ? (int)w->v[W('D')] : g->tool ? g->tool : WD.loaded_tool;
	if (d < 0 || d > NTOOLS) return fail(g, "D%d: no such tool (T1-T%d)", d, NTOOLS);
	double r = d ? g->tl_dia[d - 1] / 2 : 0;
	if (d && r <= 0) return fail(g, "D%d: tool diameter 0 in the Tools table", d);
	if (g->cc && g->cc_pend && cc_end(g) < 0) return -1;   /* switching sides: end the old one first */
	if (r <= 0) { g->cc = 0; return 0; }                  /* D0: no offset */
	bool flip = (g->mir[AX_X] != g->mir[AX_Y]) ^ ((g->sc[AX_X] < 0) != (g->sc[AX_Y] < 0));
	if (!g->cc_pend && g->cc_qn <= g->cc_qi) { memcpy(g->cc_prog, g->pos, sizeof g->cc_prog); memcpy(g->cc_apos, g->pos, sizeof g->cc_apos); }
	g->cc = flip ? 83 - code : code;
	g->cc_r = r;
	g->cc_entry = true;
	(void)emit;
	return 0;
}

/* the motion of a block while comp is on (or its output is still queued) */
static int cc_motion(gc_t *g, const words_t *w, bool stop, bool emit)
{
	if (g->plane != 17 && (g->motion == 2 || g->motion == 3)) return fail(g, "arcs outside G17 with cutter comp on");
	if (g->cc_qn <= g->cc_qi && !g->cc_pend) memcpy(g->cc_apos, g->pos, sizeof g->cc_apos);
	double real[NAXES], t[NAXES];
	memcpy(real, g->pos, sizeof real);
	memcpy(g->pos, g->cc_prog, sizeof g->pos);            /* positions are the programmed ones */
	gc_ccel_t el;
	memset(&el, 0, sizeof el);
	memcpy(el.s, g->pos, sizeof el.s);
	int r = target(g, w, false, t);
	if (r == 0) {
		el.line = g->line; el.stop = stop; el.rapid = g->motion == 0;
		memcpy(el.e, t, sizeof el.e);
		if (g->motion == 2 || g->motion == 3) {
			bool cw = g->motion == 2;
			double c0, c1;
			r = arc_centre(g, w, t, &cw, &c0, &c1);
			if (r == 0) {
				el.kind = 1; el.cw = cw; el.c0 = c0; el.c1 = c1;
				double rad = hypot(el.s[0] - c0, el.s[1] - c1);
				if (rad < 1e-6) r = fail(g, "arc with zero radius");
				el.full = hypot(t[0] - el.s[0], t[1] - el.s[1]) < 0.01;
				if (r == 0) {
					ccoff_t tmp; gc_ccel_t probe = el; probe.full = el.full;
					double len = rad * 2 * M_PI;
					if (!el.full) { tmp.arc = true; tmp.R = rad; len = cc_len(&probe, &tmp); }
					r = move_feed(g, w, len);
				}
			}
		} else if (g->motion == 1) {
			double d = 0;
			for (int a = 0; a < NAXES; a++) d += (t[a] - el.s[a]) * (t[a] - el.s[a]);
			r = move_feed(g, w, sqrt(d));
		}
		el.feed = g->bfeed;
	}
	memcpy(g->pos, real, sizeof g->pos);
	if (r < 0) return -1;
	memcpy(g->cc_prog, t, sizeof g->cc_prog);
	if (el.kind == 1 && g->cc) {                         /* the offset circle must exist */
		double t2[2], n2[2];
		cc_tan(&el, false, t2); cc_nrm(g->cc, t2, n2);
		double R1 = hypot(el.s[0] - el.c0, el.s[1] - el.c1);
		bool inward = n2[0] * (el.c0 - el.s[0]) + n2[1] * (el.c1 - el.s[1]) > 0;   /* the tool on the inside of the arc */
		if (inward && g->cc_r >= R1 - 1e-3)
			return fail(g, "cutter comp: arc radius %.3f not larger than the tool radius %.3f (line %d)", R1, g->cc_r, el.line + 1);
	}
	if (cc_add(g, &el, emit) < 0) return -1;
	(void)emit;
	return 0;
}

/* the next compensated element into the op stream */
static int cc_drain_one(gc_t *g)
{
	gc_ccel_t el = g->cc_q[g->cc_qi++];
	if (el.kind == 2) { g->q[g->qn++] = el.op; return 0; }
	g->bfeed = el.feed;
	if (el.kind == 1) {
		if (arc_begin(g, NULL, el.e, el.c0, el.c1, el.cw, 17, el.full ? 1 : 0) < 0) return -1;
		g->arc.line = el.line; g->arc.stop = el.stop;
		return 0;
	}
	gc_op_t *o = push(g, OP_LINE);
	o->rapid = el.rapid; o->line = el.line;
	memcpy(o->end, el.e, sizeof o->end);
	memcpy(g->pos, el.e, sizeof g->pos);
	if (el.stop) push(g, OP_DWELL)->line = el.line;
	return 0;
}

/* seek: no ops, the positions only */
static void cc_drain_seek(gc_t *g)
{
	for (; g->cc_qi < g->cc_qn; g->cc_qi++) if (g->cc_q[g->cc_qi].kind != 2) memcpy(g->pos, g->cc_q[g->cc_qi].e, sizeof g->pos);
	g->cc_qi = g->cc_qn = 0;
}

/* ---- one block ---- */

enum { NM_NONE, NM_G4, NM_G10, NM_G27, NM_G28, NM_G29, NM_G30, NM_G52, NM_G92, NM_G921, NM_G922, NM_G923,
	NM_G16, NM_G51, NM_G501, NM_G511, NM_G68, NM_PROBE };

/* a G51 / G51.1 factor: plain (P1.5) below 10; Fanuc 0.001 units (P1500) from 1000; between: refused */
static int scale_factor(gc_t *g, char L, double v, double *out)
{
	double m = fabs(v);
	if (m < 10) *out = v;
	else if (m >= 1000) { *out = v / 1000; warnf(g, "G51 %c%g read as factor %g (Fanuc 0.001 units)", L, v, *out); }
	else return fail(g, "G51 %c%g: factor unclear (write it as %g or %g)", L, v, v / 1000, v);
	if (*out == 0) return fail(g, "G51 scale factor 0");
	return 0;
}

static int exec_block(gc_t *g, words_t *w, bool emit, bool *call65)
{
	int nonmodal = NM_NONE, newmotion = -1, newcycle = -1, tlc = -1, cc_new = 0, probe = 0, probe_g = 0;
	bool g9 = false, g53 = false, g80 = false;
	for (int i = 0; i < w->ng; i++) {
		int c = w->g[i];
		switch (c) {
		case 0: case 10: case 20: case 30: newmotion = c / 10; break;
		case 40: nonmodal = NM_G4; break;
		case 50:
			if (w->has[W('X')] || w->has[W('Y')] || w->has[W('I')]) return fail(g, "G5 spline not supported");
			warnf(g, "G5 ignored (high-precision mode)"); break;
		case 51: case 80: warnf(g, "G%g ignored (look-ahead / smoothing mode)", c / 10.0); break;
		case 70: case 71: return fail(g, "G%g not supported (lathe / cylindrical mode)", c / 10.0);
		case 90: g9 = true; break;
		case 100: nonmodal = NM_G10; break;
		case 110: case 670: case 970: break;
		case 150: g->polar = false; break;
		case 160: nonmodal = NM_G16; break;
		case 500: for (int a = 0; a < NAXES; a++) g->sc[a] = 1; xf_update(g); break;
		case 501: nonmodal = NM_G501; break;
		case 510: nonmodal = NM_G51; break;
		case 511: nonmodal = NM_G511; break;
		case 680: nonmodal = NM_G68; break;
		case 690: g->rot_deg = 0; xf_update(g); break;
		case 400: g->ccomp = 40; cc_new = 40; break;
		case 120: case 130: return fail(g, "G%d circle pocket not supported", c / 10);
		case 170: case 180: case 190: g->plane = c / 10; break;
		case 200: g->inches = true; break;
		case 210: g->inches = false; break;
		case 270: nonmodal = NM_G27; break;
		case 280: nonmodal = NM_G28; break;
		case 290: nonmodal = NM_G29; break;
		case 300: nonmodal = NM_G30; break;
		case 281: case 301: warnf(g, "G%g ignored (G28/G30 go to the home position)", c / 10.0); break;
		case 310: case 382: case 383: case 384: case 385:
			if (!SET.probe_port) return fail(g, "G%g: no probe input set (Settings > Probe > Probe input)", c / 10.0);
			nonmodal = NM_PROBE;
			probe = c == 310 || c == 383 ? PROBE_TOUCH : c == 382 ? PROBE_TOUCH_ERR : c == 384 ? PROBE_LOSE_ERR : PROBE_LOSE;
			probe_g = c;
			break;
		case 381: return fail(g, "G38.1 not supported (G38.2 - G38.5)");
		case 320: case 330: case 331: return fail(g, "G%g threading not supported (no spindle encoder)", c / 10.0);
		case 410: case 420: case 411: case 421:
			if (SET.gc_cutcomp == 0 && !g->cc_force)
				return fail(g, "G41/G42 refused (Settings > G-code > G41/G42)");
			if (SET.gc_cutcomp == 1 && !g->cc_force) {
				g->ccomp = c / 10;
				warnf(g, "G41/G42 ignored: path cut as programmed (CAM wear mode)");
				break;
			}
			if (c % 10) return fail(g, "G%g (dynamic compensation) not supported - use G41/G42 with D", c / 10.0);
			g->ccomp = c / 10; cc_new = c / 10;
			break;
		case 430: case 440: case 490: tlc = c / 10; break;
		case 431: case 434: return fail(g, "G%g not supported", c / 10.0);
		case 520: nonmodal = NM_G52; break;
		case 530: g53 = true; break;
		case 540: case 550: case 560: case 570: case 580: case 590: g->wcs = c / 10 - 54; break;
		case 541: case 591: case 592: case 593: return fail(g, "G%g: only G54-G59 exist here", c / 10.0);
		case 600: warnf(g, "G60 ignored (single-direction approach)"); break;
		case 610: g->exact = true; break;
		case 611: case 620: case 630: warnf(g, "G%g ignored", c / 10.0); break;
		case 640:                                     /* G64 [P tol]: blend; P = path tolerance (LinuxCNC) */
			g->exact = false;
			if (w->has[W('P')]) {
				double p = w->v[W('P')] * (g->inches ? 25.4 : 1);
				if (p < 0 || p > 1) return fail(g, "G64 P%g: path tolerance must be 0 to 1 mm", w->v[W('P')]);
				g->path_tol = p;
			} else g->path_tol = -1;
			break;
		case 650: *call65 = true; break;
		case 660: return fail(g, "G66 modal macro call not supported");
		case 730: case 760: case 810: case 820: case 830: case 850: case 860: case 890: newcycle = c / 10; break;
		case 740: case 840: case 841: case 842: case 843:
			return fail(g, "tapping G%g not supported (needs a spindle synced to the feed)", c / 10.0);
		case 870: return fail(g, "G87 back boring not supported (needs spindle orientation)");
		case 880: return fail(g, "G88 not supported (needs a manual retract)");
		case 800: g80 = true; break;
		case 900: g->absolute = true; break;
		case 910: g->absolute = false; break;
		case 901: g->arc_abs = true; break;
		case 911: g->arc_abs = false; break;
		case 920: nonmodal = NM_G92; break;
		case 921: nonmodal = NM_G921; break;
		case 922: nonmodal = NM_G922; break;
		case 923: nonmodal = NM_G923; break;
		case 930: case 940: case 950: g->feedmode = c / 10; break;
		case 960: return fail(g, "G96 constant surface speed not supported (program S in rpm, G97)");
		case 980: g->retract_r = false; break;
		case 990: g->retract_r = true; break;
		case 1870: warnf(g, "G187 ignored (smoothing)"); break;
		default: return fail(g, "G%g not supported", c / 10.0);
		}
	}
	if (*call65) return 0;                                   /* G65: the words are its arguments */
	double k = inch(g);
	if (w->has[W('F')]) {
		double f = w->v[W('F')];
		if (g->feedmode == 93) g->invf = f;
		else if (g->feedmode == 95) g->feed_rev = f * k;
		else g->feed = f * k;
	}
	if (w->has[W('S')]) g->rpm = w->v[W('S')];
	if (w->has[W('T')]) g->tool = (int)w->v[W('T')];
	if (w->has[W('N')]) g->seq_no = (int)w->v[W('N')];
	g->bfeed = g->feedmode == 95 ? g->feed_rev * g->rpm : g->feed;
	if (hasm(w, 6) && emit) { gc_op_t *o = push(g, OP_PAUSE); o->ival = PAUSE_TOOL; o->value = g->tool; }
	int sp = hasm(w, 3) ? 3 : hasm(w, 4) ? 4 : hasm(w, 5) ? 0 : -1;
	if (sp >= 0 || (w->has[W('S')] && g->spindle)) {
		if (sp >= 0) g->spindle = sp;
		if (emit) { gc_op_t *o = push(g, OP_SPINDLE); o->ival = g->spindle; o->value = g->rpm; }
	}
	int cm = g->coolant;
	if (hasm(w, 8)) cm |= 1;
	if (hasm(w, 7)) cm |= 2;
	if (hasm(w, 9)) cm &= 4;
	if (hasm(w, 10)) cm |= 4;
	if (hasm(w, 11)) cm &= ~4;
	if (cm != g->coolant) { g->coolant = cm; if (emit) push(g, OP_COOLANT)->ival = cm; }
	static const int KNOWN_M[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 30, 60, 97, 98, 99 };
	for (int i = 0; i < w->nm; i++) {
		bool known = false;
		for (size_t j = 0; j < ARRAY_LEN(KNOWN_M); j++) known |= w->m[i] == KNOWN_M[j];
		if (!known) warnf(g, "M%d ignored", w->m[i]);
	}

	if (nonmodal == NM_G4) {                                 /* dwell: X seconds, or P (s or ms: Settings) */
		double s = 0;
		if (w->has[W('X')]) s = w->v[W('X')];
		else if (w->has[W('P')]) {
			s = dwell_s(w->v[W('P')]);
			if (!SET.gc_dwell_ms && s >= 100) warnf(g, "G4 P%g = %g s dwell (Fanuc P is ms: Settings > G-code)", w->v[W('P')], s);
		}
		/* the original DDCS software waits for Start on G04 P-1 (its M0 is written that way):
		 * skipping the wait would cut on while the operator still has a hand in the machine */
		if (s < 0) return fail(g, "G4 with a negative time (stock DDCS: wait for Start) - use M0");
		if (emit && s > 0) push(g, OP_DWELL)->value = s;
		return 0;
	}

	int prev_cycle = g->cycle;
	if (newmotion >= 0) { g->motion = newmotion; g->cycle = 0; }
	if (g80) g->cycle = 0;                                   /* back to the G0/G1 mode from before */
	if (newcycle >= 0) {
		g->cycle = newcycle;
		if (newcycle == 76) warnf(g, "G76 without spindle orientation: dwell and feed out (like G89)");
	}

	if (tlc == 49) { g->tlo_code = 49; g->tlo = 0; reshift(g); }
	else if (tlc == 43 || tlc == 44) {
		g->tlo_code = tlc;
		int h = w->has[W('H')] ? (int)w->v[W('H')] : g->tool ? g->tool : WD.loaded_tool;
		if (!SET.gc_tlo) { g->tlo = 0; warnf(g, "G%d ignored: Z is touched off per tool (Settings > G-code)", tlc); }
		else {
			if (h < 0 || h > NTOOLS) return fail(g, "H%d: no such tool (T1-T%d)", h, NTOOLS);
			g->tlo = h ? (tlc == 43 ? 1 : -1) * g->tl_len[h - 1] : 0;
		}
		reshift(g);
	}

	bool any_axis = false;
	for (int a = 0; a < NAXES; a++) any_axis |= axis_word(w, a);
	/* machine coordinates only mean something once homed: remembered so a run can be refused */
	if ((g53 && any_axis) || nonmodal == NM_G28 || nonmodal == NM_G29 || nonmodal == NM_G30) g->mc_last = g->line;
	if (g->mc_line < 0 && ((g53 && any_axis) || nonmodal == NM_G28 || nonmodal == NM_G29 || nonmodal == NM_G30)) g->mc_line = g->line;
	double t[NAXES];

	if (cc_new && cc_switch(g, w, cc_new, emit) < 0) return -1;
	if (g->cc || g->cc_pend) {
		if (hasm(w, 6)) return fail(g, "tool change (M6) with cutter comp on: G40 first");
		if (nonmodal >= NM_G10 && nonmodal != NM_G10) return fail(g, "this code with cutter comp on is not supported: G40 first");
		if (nonmodal == NM_G10 && (int)w->v[W('L')] == 20) return fail(g, "G10 L20 with cutter comp on: G40 first");
		if (g->cycle) return fail(g, "canned cycles with cutter comp on: G40 first");
		if (g53) return fail(g, "G53 with cutter comp on: G40 first");
		if (nonmodal == NM_PROBE) return fail(g, "probing with cutter comp on: G40 first");
	}
	if (nonmodal == NM_G16 || nonmodal == NM_G51 || nonmodal == NM_G501 || nonmodal == NM_G511 || nonmodal == NM_G68) {
		/* transforms: the axis words in this block are centres (program coordinates; an
		 * omitted one is the current position), not a move */
		double cur[NAXES];
		prog_pos(g, cur);
		int a0, a1;
		plane_axes(g->plane, &a0, &a1, NULL);
		double cen[NAXES];
		for (int a = 0; a < NAXES; a++) cen[a] = axis_word(w, a) ? w->v[AXL[a] - 'A'] * unit(g, a) : cur[a];
		if (nonmodal == NM_G16) {
			if (!g->absolute) return fail(g, "G16 polar coordinates in G91 not supported");
			g->polar = true;
			g->pol_r = hypot(cur[a0], cur[a1]);
			g->pol_a = atan2(cur[a1], cur[a0]) * 180 / M_PI;
		} else if (nonmodal == NM_G51) {
			if (g->rot_deg != 0) return fail(g, "G51 while G68 is on: cancel the rotation first (G69)");
			bool per = w->has[W('I')] || w->has[W('J')] || w->has[W('K')];
			if (!per && !w->has[W('P')]) return fail(g, "G51 needs P (or I J K)");
			static const char IJK[3] = { 'I', 'J', 'K' };
			for (int a = 0; a < 3; a++) {
				double f = 1;
				if (per) { if (w->has[IJK[a] - 'A'] && scale_factor(g, IJK[a], w->v[IJK[a] - 'A'], &f) < 0) return -1; }
				else if (scale_factor(g, 'P', w->v[W('P')], &f) < 0) return -1;
				g->sc[a] = f; g->sc_c[a] = cen[a];
			}
		} else if (nonmodal == NM_G511 || nonmodal == NM_G501) {
			if (g->rot_deg != 0 || g->sc[AX_X] != 1 || g->sc[AX_Y] != 1 || g->sc[AX_Z] != 1)
				if (nonmodal == NM_G511) return fail(g, "G51.1 while G51 / G68 is on: set the mirror first");
			for (int a = 0; a < NAXES; a++) {
				if (nonmodal == NM_G501) { if (axis_word(w, a) || !any_axis_word(w)) g->mir[a] = false; continue; }
				if (axis_word(w, a)) { g->mir[a] = true; g->mir_c[a] = cen[a]; }
			}
			if (nonmodal == NM_G511 && !any_axis_word(w)) return fail(g, "G51.1 needs the axis to mirror (X / Y / Z)");
		} else {                                             /* G68 */
			if (!w->has[W('R')]) return fail(g, "G68 needs R (the angle)");
			g->rot_a0 = a0; g->rot_a1 = a1;
			if (g->rot_deg == 0 || g->absolute) { g->rot_c0 = cen[a0]; g->rot_c1 = cen[a1]; }
			g->rot_deg = (g->absolute ? 0 : g->rot_deg) + w->v[W('R')];   /* G91: R adds to the angle */
			if (g->rot_deg == 0) g->rot_deg = 1e-300;                     /* "on, at 0": keeps the frame */
		}
		xf_update(g);
		return 0;
	}

	switch (nonmodal) {
	case NM_PROBE: {                                         /* one feed move that stops at the touch */
		if (!any_axis) return fail(g, "G%g needs an axis word (where to search)", probe_g / 10.0);
		if (g53) return fail(g, "G%g with G53 not supported", probe_g / 10.0);
		if (target(g, w, false, t) < 0) return -1;
		double d = 0;
		for (int a = 0; a < NAXES; a++) d += (t[a] - g->pos[a]) * (t[a] - g->pos[a]);
		if (d < 1e-12) return fail(g, "G%g: the target is where it already is", probe_g / 10.0);
		if (move_feed(g, w, sqrt(d)) < 0) return -1;
		if (g->bfeed <= 0) return fail(g, "G%g without a feed (F)", probe_g / 10.0);
		if (emit) { gc_op_t *o = push(g, OP_LINE); memcpy(o->end, t, sizeof o->end); o->probe = (int8_t)probe; }
		memcpy(g->pos, t, sizeof g->pos);
		memcpy(g->probe_at, t, sizeof g->probe_at);
		g->probe_ok = probe == PROBE_TOUCH && probe_g == 383 ? 0 : probe == PROBE_LOSE ? 0 : 1;
		g->probed = true;
		return 0;
	}
	case NM_G10: {                                           /* G10 L2 / L20 Pn: work offsets; L1 / L10-L13: tools */
		int l = (int)w->v[W('L')], p = (int)w->v[W('P')];
		if (l == 2 || l == 20) {
			if (l == 20 && (g->xf || g->polar)) return fail(g, "G10 L20 while G68 / G51 / G51.1 / G16 is on not supported");
			int idx = p ? p - 1 : g->wcs;
			if (idx < 0 || idx >= NWCS) return fail(g, "G10 P%d out of range (P1-P%d)", p, NWCS);
			for (int a = 0; a < NAXES; a++) {
				if (!axis_word(w, a)) continue;
				double v = w->v[AXL[a] - 'A'] * unit(g, a);
				double rest = g->g52[a] + g->g92[a] + (a == AX_Z ? g->tlo : 0);
				if (l == 20) g->wcs_off[idx][a] = g->pos[a] - rest - v;
				else if (!g->absolute) g->wcs_off[idx][a] += v;           /* Fanuc: G91 G10 L2 adds */
				else g->wcs_off[idx][a] = v;
				if (g->apply_g10) WD.wcs[idx].off[a] = g->wcs_off[idx][a];
			}
		} else if (l == 1 || l == 10 || l == 12) {
			if (p < 1 || p > NTOOLS) return fail(g, "G10 L%d P%d: no such tool (1-%d)", l, p, NTOOLS);
			if (l == 1 && w->has[W('Z')]) g->tl_len[p - 1] = w->v[W('Z')] * k;
			if (l == 10 && w->has[W('R')]) g->tl_len[p - 1] = w->v[W('R')] * k;
			if ((l == 1 || l == 12) && w->has[W('R')]) g->tl_dia[p - 1] = 2 * w->v[W('R')] * k;
			if (g->apply_g10) { WD.tool[p - 1].len = g->tl_len[p - 1]; WD.tool[p - 1].dia = g->tl_dia[p - 1]; }
		} else if (l == 11 || l == 13) warnf(g, "G10 L%d ignored (no wear offsets)", l);
		else return fail(g, "G10 L%d not supported", l);
		return 0;
	}
	case NM_G92:                                             /* the current position reads the given values */
		if (!any_axis) return fail(g, "G92 needs an axis word");
		if (g->xf || g->polar) return fail(g, "G92 while G68 / G51 / G51.1 / G16 is on not supported");
		for (int a = 0; a < NAXES; a++) {
			if (!axis_word(w, a)) continue;
			g->g92[a] = 0; reshift(g);
			g->g92[a] = g->pos[a] - off(g, a) - w->v[AXL[a] - 'A'] * unit(g, a);
			g->g92_saved[a] = g->g92[a];
		}
		reshift(g);
		return 0;
	case NM_G921: memset(g->g92, 0, sizeof g->g92); memset(g->g92_saved, 0, sizeof g->g92_saved); reshift(g); return 0;
	case NM_G922: memset(g->g92, 0, sizeof g->g92); reshift(g); return 0;
	case NM_G923: memcpy(g->g92, g->g92_saved, sizeof g->g92); reshift(g); return 0;
	case NM_G52:
		for (int a = 0; a < NAXES; a++) if (axis_word(w, a)) g->g52[a] = w->v[AXL[a] - 'A'] * unit(g, a);
		reshift(g);
		return 0;
	case NM_G28: case NM_G30:                                /* via the named point, then those axes home */
		if (nonmodal == NM_G30) warnf(g, "G30 goes to the home position (no 2nd reference point)");
		if (any_axis) {
			if (target(g, w, false, t) < 0) return -1;
			move(g, t, true, emit);
			memcpy(g->mid, t, sizeof g->mid); g->mid_set = true;
			for (int a = 0; a < NAXES; a++) if (axis_word(w, a)) { t[a] = SET.ax[a].home_pos; g->named |= (uint8_t)(1 << a); }
			move(g, t, true, emit);
		} else {                                             /* no axis named: Z home first, then the rest */
			g->named = 0x0F;
			memcpy(t, g->pos, sizeof t);
			t[AX_Z] = SET.ax[AX_Z].home_pos;
			move(g, t, true, emit);
			for (int a = 0; a < NAXES; a++) t[a] = SET.ax[a].home_pos;
			move(g, t, true, emit);
		}
		return 0;
	case NM_G29:                                             /* from home: via the G28 point to the named one */
		if (!g->mid_set) return fail(g, "G29 without a G28 before it");
		if (!any_axis) return 0;
		memcpy(t, g->pos, sizeof t);
		for (int a = 0; a < NAXES; a++) if (axis_word(w, a)) t[a] = g->mid[a];
		move(g, t, true, emit);
		if (target(g, w, false, t) < 0) return -1;
		move(g, t, true, emit);
		return 0;
	case NM_G27:
		warnf(g, "G27 moves to the point but does not check it is home");
		if (!any_axis) return 0;
		if (target(g, w, false, t) < 0) return -1;
		move(g, t, true, emit);
		return 0;
	}

	if (g->cycle) {
		if (g->feedmode == 93) return fail(g, "canned cycles in G93 (inverse time) not supported");
		if (g->mir[AX_Z] || g->sc[AX_Z] != 1 || (g->rot_deg != 0 && (g->rot_a0 == AX_Z || g->rot_a1 == AX_Z)))
			return fail(g, "canned cycles with Z mirrored, scaled or rotated not supported");
		double zoff = off(g, AX_Z);
		if (!prev_cycle) { g->cy_init = g->cy_r = g->cy_z = g->pos[AX_Z]; g->cy_q = g->cy_p = 0; }
		/* R, Z, Q, P stay in force for the following holes; in G91, R is from the start level
		 * and Z from R */
		if (w->has['R' - 'A']) g->cy_r = w->v['R' - 'A'] * k + (g->absolute ? zoff : g->cy_init);
		if (w->has['Z' - 'A']) g->cy_z = w->v['Z' - 'A'] * k + (g->absolute ? zoff : g->cy_r);
		if (w->has['Q' - 'A']) g->cy_q = fabs(w->v['Q' - 'A'] * k);
		if (w->has['P' - 'A']) g->cy_p = dwell_s(w->v['P' - 'A']);
		if (!any_axis) return 0;
		int reps = w->has[W('K')] ? (int)w->v[W('K')] : w->has[W('L')] ? (int)w->v[W('L')] : 1;
		if (reps <= 0) return 0;                             /* K0: the data only */
		if (g->cy_z >= g->cy_r - 1e-9) return fail(g, "G%d: hole bottom Z not below R", g->cycle);
		g->named |= 1 << AX_Z;
		if (target(g, w, false, t) < 0) return -1;              /* only its X/Y are used */
		double inc[2] = { 0, 0 };
		if (!g->absolute) { inc[0] = t[AX_X] - g->pos[AX_X]; inc[1] = t[AX_Y] - g->pos[AX_Y]; }
		if (!emit) {
			g->pos[AX_X] = t[AX_X] + inc[0] * (reps - 1); g->pos[AX_Y] = t[AX_Y] + inc[1] * (reps - 1);
			g->pos[AX_Z] = g->retract_r ? g->cy_r : fmax(g->cy_init, g->cy_r);
			return 0;
		}
		hole_start(g, t);
		g->hole.reps = reps - 1; g->hole.inc[0] = inc[0]; g->hole.inc[1] = inc[1];
		return 0;
	}
	if (!any_axis) return 0;
	if (g->cc || g->cc_qn > g->cc_qi) return cc_motion(g, w, g9 || g->exact, emit);
	if (target(g, w, g53, t) < 0) return -1;
	if (!emit) {                       /* seek: just track position */
		memcpy(g->pos, t, sizeof t);
		return 0;
	}
	bool stop = g9 || g->exact;
	if (g53 || g->motion == 0) line_to(g, t, true);
	else if (g->motion == 1) {
		double d = 0;
		for (int a = 0; a < NAXES; a++) d += (t[a] - g->pos[a]) * (t[a] - g->pos[a]);
		if (move_feed(g, w, sqrt(d)) < 0) return -1;
		line_to(g, t, false);
	} else if (g->motion == 2 || g->motion == 3) {
		if (start_arc(g, w, t, g->motion == 2) < 0) return -1;
		g->arc.stop = stop;
		return 0;
	}
	if (stop) push(g, OP_DWELL);       /* G9 / G61: a zero dwell makes the planner stop here */
	return 0;
}

/* M98 (O subprogram), M97 (N label, same program), G65 (macro with arguments) */
static int call(gc_t *g, int kind, const words_t *w)
{
	if (!w->has[W('P')]) return fail(g, "%s without P", kind == 65 ? "G65" : kind == 97 ? "M97" : "M98");
	if (g->sp >= GC_DEPTH) return fail(g, "calls nested deeper than %d", GC_DEPTH);
	long prog = lround(w->v[W('P')]);
	int reps = w->has[W('L')] ? (int)w->v[W('L')] : w->has[W('K')] && kind != 65 ? (int)w->v[W('K')] : 1;
	size_t at; int line;
	char letter = kind == 97 ? 'N' : 'O';
	bool found = prog >= 0 && find_label(g, letter, (int)prog, &at, &line);
	if (!found && kind == 98 && prog > 9999 && !w->has[W('L')]) {   /* Fanuc M98 P30100 = O0100 three times */
		reps = (int)(prog / 10000); prog %= 10000;
		found = find_label(g, 'O', (int)prog, &at, &line);
	}
	if (!found) return fail(g, "%s P%ld: no %c%ld in this file", kind == 65 ? "G65" : kind == 97 ? "M97" : "M98", prog, letter, prog);
	if (reps <= 0) return 0;
	if (letter == 'O') { at = line_after(g, at); line++; }
	int s = g->sp;
	g->st[s].ret = g->cur; g->st[s].ret_line = g->line + 1;
	g->st[s].sub = at; g->st[s].sub_line = line;
	g->st[s].reps = reps - 1; g->st[s].macro = kind == 65;
	if (kind == 65) {
		/* argument specification I: A B C I J K D E F H M Q R S T U V W X Y Z -> #1 ... #26 */
		static const signed char ARG[26] = { 1, 2, 3, 7, 8, 9, 0, 11, 4, 5, 6, 0, 13, 0, 0, 0, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26 };
		g->lvl++;
		for (int i = 0; i < 33; i++) g->loc[g->lvl][i] = VACANT;
		for (int L = 0; L < 26; L++) if (ARG[L] && w->has[L]) g->loc[g->lvl][ARG[L] - 1] = w->v[L];
		if (w->nm) g->loc[g->lvl][12] = w->m[0];
	}
	g->sp++;
	memset(g->dos[g->sp], 0, sizeof g->dos[g->sp]);
	return jump(g, at, line);
}

static int ret(gc_t *g, const words_t *w)
{
	if (g->sp == 0) {
		if (rest_has_end(g)) return fail(g, "M99 outside a subprogram: put the main program first");
		warnf(g, "M99 in the main program: ends it (no endless repeat)");
		g->cur = g->len;
		return 0;
	}
	int s = g->sp - 1;
	if (g->st[s].reps > 0) {
		g->st[s].reps--;
		memset(g->dos[g->sp], 0, sizeof g->dos[g->sp]);
		return jump(g, g->st[s].sub, g->st[s].sub_line);
	}
	if (g->st[s].macro) g->lvl--;
	g->sp--;
	if (jump(g, g->st[s].ret, g->st[s].ret_line) < 0) return -1;
	if (w->has[W('P')]) {                                     /* M99 Pn: back to N n of the caller */
		size_t at; int line;
		if (!find_label(g, 'N', (int)w->v[W('P')], &at, &line)) return fail(g, "M99 P%g: no N%g", w->v[W('P')], w->v[W('P')]);
		return jump(g, at, line);
	}
	return 0;
}

/* the line after END m (WHILE was false) */
static int skip_to_end(gc_t *g, int m)
{
	size_t i = g->cur; int ln = g->line + 1;
	while (i < g->len) {
		char b[256]; size_t n = 0; int depth = 0;
		size_t e = line_after(g, i);
		for (size_t j = i; j < e && n + 1 < sizeof b; j++) {
			char c = g->text[j];
			if (c == ';' && !depth) break;
			if (c == '(') depth++;
			else if (c == ')' && depth) depth--;
			else if (!depth && !isspace((unsigned char)c)) b[n++] = (char)toupper((unsigned char)c);
		}
		b[n] = 0;
		for (char *s = strstr(b, "END"); s; s = strstr(s + 1, "END")) {
			if (s > b && isalpha((unsigned char)s[-1])) continue;
			char *q = s + 3;
			if (atoi(q) == m && isdigit((unsigned char)*q)) return jump(g, e, ln + 1);
		}
		i = e; ln++;
	}
	return fail(g, "WHILE ... DO%d without END%d", m, m);
}

static int next_block(gc_t *g, bool emit)
{
	char buf[512];
	words_t w;
	size_t lstart = g->cur;
	if (!read_line(g, buf, sizeof buf)) {
		if (g->sp > 0) { fail(g, "end of file inside a subprogram (no M99)"); g->err_line = g->line; return -1; }
		if (g->cc_pend) { cc_end(g); return 1; }          /* the last compensated move */
		return 0;
	}
	g->emit_now = emit;
	bool call65 = false;
	if (g->cut) { fail(g, "line longer than %d characters", (int)sizeof buf - 1); goto bad; }
	if (parse(g, buf, &w) < 0) goto bad;
	if (w.skip) return 1;
	if (w.pct) {                                              /* the closing % ends the tape */
		if (g->started) {
			if (g->sp > 0) { fail(g, "%% inside a subprogram (no M99)"); goto bad; }
			g->cur = g->len;
		}
		return 1;
	}
	if (w.has[W('O')]) {
		if (g->started && g->sp == 0) {                       /* the next program in the file */
			warnf(g, "main program ends at O%g (no M30)", w.v[W('O')]);
			g->cur = g->len;
			return 1;
		}
		if (g->started) { fail(g, "O%g reached inside a subprogram (no M99)", w.v[W('O')]); goto bad; }
		g->prog_no = (int)w.v[W('O')];
	}
	if (w.nwords || w.stmt) g->started = true;
	g->cc_in_exec = true;
	if (exec_block(g, &w, emit, &call65) < 0 || g->bad) goto bad;
	if (call65) { g->cc_in_exec = false; if (call(g, 65, &w) < 0) goto bad; return 1; }
	if (emit) {
		if (hasm(&w, 0) || hasm(&w, 60)) gc_pause(g, PAUSE_M0);
		if (hasm(&w, 1)) gc_pause(g, PAUSE_M1);
	}
	if (hasm(&w, 2) || hasm(&w, 30)) {
		if (emit) push(g, OP_END);
		if (g->cc_pend || g->cc) cc_end(g);
		g->cc_in_exec = false;
		g->cur = g->len; g->sp = 0; g->lvl = 0; return 1;
	}
	/* flow: at most one of these per block */
	if (w.end_m) {
		if (!g->dos[g->sp][w.end_m].on) { fail(g, "END%d without WHILE ... DO%d", w.end_m, w.end_m); goto bad; }
		if (jump(g, g->dos[g->sp][w.end_m].cur, g->dos[g->sp][w.end_m].line) < 0) goto bad;
	} else if (w.while_m) {
		if (w.while_ok) { g->dos[g->sp][w.while_m].cur = lstart; g->dos[g->sp][w.while_m].line = g->line; g->dos[g->sp][w.while_m].on = true; }
		else { g->dos[g->sp][w.while_m].on = false; if (skip_to_end(g, w.while_m) < 0) goto bad; }
	} else if (w.jump >= 0) {
		size_t at; int line;
		if (!find_label(g, 'N', w.jump, &at, &line)) { fail(g, "GOTO %d: no N%d", w.jump, w.jump); goto bad; }
		if (jump(g, at, line) < 0) goto bad;
	} else if (hasm(&w, 98) || hasm(&w, 97)) {
		if (call(g, hasm(&w, 98) ? 98 : 97, &w) < 0) goto bad;
	} else if (hasm(&w, 99)) {
		if (ret(g, &w) < 0) goto bad;
	}
	g->cc_in_exec = false;
	if (g->bad) goto bad;
	return 1;
bad:
	g->cc_in_exec = false;
	g->err_line = g->line;
	return -1;
}

int gc_next(gc_t *g, gc_op_t *op)
{
	for (;;) {
		if (g->qi < g->qn) { *op = g->q[g->qi++]; return 1; }
		g->qi = g->qn = 0;
		if (g->arc.on) { arc_chord(g); continue; }
		if (g->hole.on) { hole_step(g); continue; }
		if (g->cc_qi < g->cc_qn) { if (cc_drain_one(g) < 0) { g->err_line = g->line; return -1; } continue; }
		g->cc_qi = g->cc_qn = 0;
		int r = next_block(g, true);
		if (r <= 0) return r;
	}
}

void (*gc_yield)(void);

void gc_probe_done(gc_t *g, const double at[NAXES], bool touched)
{
	memcpy(g->pos, at, sizeof g->pos);
	memcpy(g->probe_at, at, sizeof g->probe_at);
	g->probe_ok = touched;
	g->probed = true;
}

int gc_seek(gc_t *g, int line)
{
	unsigned n = 0;
	while (g->line + 1 != line) {                 /* != : after a jump the next line can be any */
		if (gc_yield && (++n & 1023) == 0) gc_yield();
		size_t before = g->cur;
		int r = next_block(g, false);
		if (r < 0) return -1;
		cc_drain_seek(g);
		if (r == 0 || (g->cur == before && !g->flow) || g->cur >= g->len) break;
	}
	return 0;
}
