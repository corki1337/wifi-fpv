// SPDX-License-Identifier: MIT
// A small neural network that cleans the picture, as OpenGL shaders: no other libraries needed. It works on cells of 4x4 pixels and gets
// this field, its own last picture and a memory, both moved along the motion. It never waits for later fields.
// Some things were set by hand before it learned. The last picture is taken moved or standing still, whichever fits this field better, pixel
// by pixel: text stands still, the world moves. Two detectors find dropouts: lines that differ from the last picture where the lines around
// don't, and filters that hear a dropout's dashes. Every pixel has a switch, "take the last picture instead", and every piece of a line another,
// "take what the good lines above and below say"; the detectors pull them and the network corrects.
// On-screen text looks much like a dropout, and once wiped it would stay wiped: every next field would differ from the last picture. So a slow
// average of the fields keeps what stands still on the screen, and where it and this field agree, the last picture has to give way.
// Everything is counted from the first line this field brought, so both kinds of field look the same to it.
#include <SDL2/SDL_opengl.h>

struct AiNet {
#define AI1(X) X(void, GenTextures, (GLsizei, GLuint *)) X(void, DeleteTextures, (GLsizei, const GLuint *)) X(void, BindTexture, (GLenum, GLuint)) X(void, TexParameteri, (GLenum, GLenum, GLint)) X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
	X(void, Begin, (GLenum)) X(void, End, ()) X(void, Vertex2f, (GLfloat, GLfloat)) X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) X(void, GetIntegerv, (GLenum, GLint *)) X(void, PushAttrib, (GLbitfield)) X(void, PopAttrib, ()) X(void, Disable, (GLenum)) X(void, PixelStorei, (GLenum, GLint)) \
	X(void, Finish, ()) X(GLenum, GetError, ()) X(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) X(void, Clear, (GLbitfield))
#define AIF(X) X(CREATESHADER, CreateShader) X(SHADERSOURCE, ShaderSource) X(COMPILESHADER, CompileShader) X(GETSHADERIV, GetShaderiv) X(GETSHADERINFOLOG, GetShaderInfoLog) X(CREATEPROGRAM, CreateProgram) X(ATTACHSHADER, AttachShader) \
	X(LINKPROGRAM, LinkProgram) X(GETPROGRAMIV, GetProgramiv) X(USEPROGRAM, UseProgram) X(GETUNIFORMLOCATION, GetUniformLocation) X(UNIFORM1I, Uniform1i) X(UNIFORM4F, Uniform4f) X(UNIFORM2I, Uniform2i) X(ACTIVETEXTURE, ActiveTexture) \
	X(GENFRAMEBUFFERS, GenFramebuffers) X(BINDFRAMEBUFFER, BindFramebuffer) X(FRAMEBUFFERTEXTURE2D, FramebufferTexture2D) X(CHECKFRAMEBUFFERSTATUS, CheckFramebufferStatus) X(DRAWBUFFERS, DrawBuffers) X(GENBUFFERS, GenBuffers) X(BINDBUFFER, BindBuffer) X(BUFFERDATA, BufferData) \
	X(BINDBUFFERBASE, BindBufferBase) X(GETUNIFORMBLOCKINDEX, GetUniformBlockIndex) X(UNIFORMBLOCKBINDING, UniformBlockBinding) X(DELETEBUFFERS, DeleteBuffers)
#define X(U, N) PFNGL##U##PROC N = nullptr;
	AIF(X)
#undef X
#define X(R, N, A) R (APIENTRY *N) A = nullptr;
	AI1(X)
#undef X
	typedef std::string S; static S n(int k) { return std::to_string(k); }
	static constexpr int IN = 15, TAPS = 13, RING = 6, OUT = 16; int C = 0, L = 0, T = 0, H = 0, side = 0; bool ok = false; float ms = 0, pull[2] = {}, hear[4] = {}, ear[TAPS][8] = {};
	GLuint field = 0, vec = 0, pack[IN] = {}, out[OUT] = {}, both = 0, prev = 0, rough = 0, drop = 0, loud = 0, dash = 0, good = 0, fixY = 0, fixC = 0, text[2] = {}, Y[2] = {}, U[2] = {}, M[2][2] = {}, rgb[RING] = {}; std::vector<GLuint> a[2], ub; GLuint fbo = 0, pPack[2] = {}, pBoth = 0, pPrev = 0, pRough = 0, pDrop = 0, pLoud = 0, pDash = 0, pGood = 0, pFixY = 0, pFixC = 0, pText = 0, pFirst = 0, pMid = 0, pSkip = 0, pLast = 0, pY = 0, pU = 0, pM = 0, pRgb = 0;
	uint64_t done = 0, made[RING] = {}; int oldshift = 0;

	GLuint program(const S &fs) {
		auto sh = [&](GLenum k, const S &s) { GLuint x = CreateShader(k); const char *p = s.c_str(); ShaderSource(x, 1, &p, nullptr); CompileShader(x); GLint g = 0; GetShaderiv(x, GL_COMPILE_STATUS, &g); if (!g) { char b[800] = ""; GetShaderInfoLog(x, sizeof b, nullptr, b); fprintf(stderr, "ai: %s\n", b); } return x; };
		GLuint p = CreateProgram(); AttachShader(p, sh(GL_VERTEX_SHADER, "#version 130\nvoid main() { gl_Position = vec4(gl_Vertex.xy, 0., 1.); }")); AttachShader(p, sh(GL_FRAGMENT_SHADER, "#version 130\n#extension GL_ARB_uniform_buffer_object : require\n#extension GL_ARB_explicit_attrib_location : require\n" + fs)); LinkProgram(p);
		GLint g = 0; GetProgramiv(p, GL_LINK_STATUS, &g); if (!g) return 0;
		UseProgram(p); for (int k = 0; k < 16; k++) { GLint l = GetUniformLocation(p, ("t" + n(k)).c_str()); if (l >= 0) Uniform1i(l, k); } GLuint b = GetUniformBlockIndex(p, "K"); if (b != GL_INVALID_INDEX) UniformBlockBinding(p, b, 0); return p;
	}
	static S outs(int c) { S s; for (int o = 0; o < c; o++) s += "layout(location=" + n(o) + ") out vec4 o" + n(o) + ";\n"; return s; }
	GLuint layer(int in, int k, bool skip, bool last) {  // four textures out; weights as 4x4 matrices
		S s = "layout(std140) uniform K { mat4 m[" + n(k * k * in * 4) + "]; vec4 b[4]; };\nuniform ivec2 size, first;\n" + outs(4); for (int i = 0; i < in; i++) s += "uniform sampler2D t" + n(i) + ";\n";
		s += "void main() { ivec2 p = ivec2(gl_FragCoord.xy), z = size - 1; vec4 v, r0 = b[0], r1 = b[1], r2 = b[2], r3 = b[3];\n";
		if (skip) for (int o = 0; o < 4; o++) s += "vec4 x" + n(o) + " = vec4(0.);\n";
		for (int i = 0; i < in; i++) for (int j = 0; j < k * k; j++) {
			s += "v = texelFetch(t" + n(i) + ", " + (k == 1 ? S("p") : "clamp(p + ivec2(" + n(j % 3 - 1) + ", " + n(j / 3 - 1) + "), ivec2(0), z)") + ", 0);"; for (int o = 0; o < 4; o++) s += " r" + n(o) + " += m[" + n((o * in + i) * k * k + j) + "] * v;"; s += "\n";
			if (skip && j == 4) s += "if (first.x == " + n(i / 4) + ") x" + n(i % 4) + " = v;\n"; }
		for (int o = 0; o < 4; o++) { S r = "r" + n(o); s += "o" + n(o) + " = " + (last ? r : "max(" + r + ", .1 * " + r + ")" + (skip ? " + x" + n(o) : "")) + ";\n"; }
		return program(s + "}");
	}
	static S cubic() { return "vec4 cubic(float f) { return vec4(((-.5 * f + 1.) * f - .5) * f, (1.5 * f - 2.5) * f * f + 1., ((-1.5 * f + 2.) * f + .5) * f, (.5 * f - .5) * f * f); }\n"   // never outside the four nearest pixels, so nothing rings
		"float sharp(sampler2D t, vec2 q) { ivec2 z = textureSize(t, 0) - 1; q = clamp(q, vec2(0.), vec2(z)); vec2 b = floor(q); vec4 a = cubic(q.x - b.x), c = cubic(q.y - b.y); float s = 0., lo = 9., hi = -9.;\n"
		"for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) { float v = texelFetch(t, clamp(ivec2(b) + ivec2(i, j) - 1, ivec2(0), z), 0).r; s += a[i] * c[j] * v; if ((i == 1 || i == 2) && (j == 1 || j == 2)) { lo = min(lo, v); hi = max(hi, v); } } return clamp(s, lo, hi); }\n"; }
	GLuint texture(int w, int h, GLint f, bool lin) { GLuint t; GenTextures(1, &t); BindTexture(GL_TEXTURE_2D, t); TexImage2D(GL_TEXTURE_2D, 0, f, w, h, 0, GL_RGBA, GL_FLOAT, nullptr); for (GLenum e : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) TexParameteri(GL_TEXTURE_2D, e, lin ? GL_LINEAR : GL_NEAREST); for (GLenum e : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) TexParameteri(GL_TEXTURE_2D, e, GL_CLAMP_TO_EDGE); return t; }
	bool functions() {
#define X(U, N) N = (PFNGL##U##PROC)SDL_GL_GetProcAddress("gl" #N); if (!N) return false;
		AIF(X)
#undef X
#define X(R, N, A) N = (R (APIENTRY *) A)SDL_GL_GetProcAddress("gl" #N); if (!N) return false;
		AI1(X)
#undef X
		return SDL_GL_ExtensionSupported("GL_ARB_uniform_buffer_object") && SDL_GL_ExtensionSupported("GL_ARB_explicit_attrib_location") && SDL_GL_ExtensionSupported("GL_ARB_texture_rg") && SDL_GL_ExtensionSupported("GL_ARB_framebuffer_object");
	}
	static float f16(uint16_t h) { int e = h >> 10 & 31, m = h & 1023; float f = e ? std::ldexp(1024.f + m, e - 25) : std::ldexp(float(m), -24); return h & 0x8000 ? -f : f; }
	struct State { AiNet &g; GLint prog = 0, fb = 0; State(AiNet &g) : g(g) { g.GetIntegerv(GL_CURRENT_PROGRAM, &prog); g.GetIntegerv(GL_FRAMEBUFFER_BINDING, &fb); g.PushAttrib(GL_ALL_ATTRIB_BITS); g.PixelStorei(GL_UNPACK_ROW_LENGTH, 0); g.PixelStorei(GL_UNPACK_ALIGNMENT, 4); for (GLenum e : {GL_BLEND, GL_SCISSOR_TEST, GL_DEPTH_TEST, GL_CULL_FACE, GL_ALPHA_TEST, GL_STENCIL_TEST}) g.Disable(e); } ~State() { g.BindFramebuffer(GL_FRAMEBUFFER, fb); g.PopAttrib(); g.ActiveTexture(GL_TEXTURE0); g.UseProgram(prog); } };
	bool load(const std::string &file) {
		ok = false; std::ifstream f(file, std::ios::binary); char mg[4]; int32_t d[2]; if (!f.read(mg, 4) || memcmp(mg, "FPV4", 4) || !f.read((char *)d, 8) || !f.read((char *)pull, 8) || !f.read((char *)hear, 16) || !f.read((char *)ear, sizeof ear) || !functions()) return false;
		C = d[0]; L = d[1]; T = C / 4; if (C < 16 || C > 64 || C % 16 || L < 2 || L > 16) return false;
		GLint big = 0; GetIntegerv(GL_MAX_UNIFORM_BLOCK_SIZE, &big); if (big < 40000) return false;
		while (GetError()) {}
		State keep(*this); ub.assign(L * (T / 4) + OUT / 4, 0); GenBuffers(ub.size(), ub.data()); size_t u = 0;
		for (int l = 0; l <= L; l++) {
			int k = l < L ? 3 : 1, in = l ? C : IN * 4, o = l < L ? C : OUT * 4, kk = k * k; std::vector<uint16_t> w(size_t(o) * in * kk), b(o); if (!f.read((char *)w.data(), w.size() * 2) || !f.read((char *)b.data(), b.size() * 2)) return false;
			for (int q = 0; q < o / 16; q++) {
				std::vector<float> m(size_t(in / 4) * 4 * kk * 16 + 16);
				for (int oo = 0; oo < 4; oo++) for (int i = 0; i < in / 4; i++) for (int j = 0; j < kk; j++) for (int c = 0; c < 4; c++) for (int r = 0; r < 4; r++) m[(size_t(oo * (in / 4) + i) * kk + j) * 16 + c * 4 + r] = f16(w[(size_t(q * 16 + oo * 4 + r) * in + i * 4 + c) * kk + j]);
				for (int r = 0; r < 16; r++) m[m.size() - 16 + r] = f16(b[q * 16 + r]);
				BindBuffer(GL_UNIFORM_BUFFER, ub[u++]); BufferData(GL_UNIFORM_BUFFER, m.size() * 4, m.data(), GL_STATIC_DRAW);
			}
		}
		// t0: field (its own lines, RGB), t1: motion, t2..t5: last brightness, colour, memory. at.x: has a past, at.y: change of parity, at.z: snr/40
		const S common = "uniform sampler2D t0, t1, t2, t3, t4, t5; uniform ivec2 size; uniform vec4 at;\nconst vec3 LY = vec3(.299, .587, .114);\nvec3 px(int x, int l) { return texelFetch(t0, ivec2(x, clamp(l, 0, size.y * 2 - 1)), 0).rgb; }\nfloat Yf(int x, int l) { return dot(px(x, l), LY); }\n"
			"vec2 Cf(int x, int l) { vec3 c = (px(2 * x, l) + px(2 * x + 1, l)) / 2.; float y = dot(c, LY); return vec2(.492 * (c.b - y), .877 * (c.r - y)); }\nfloat base(int x, int y) { return y % 2 == 0 ? Yf(x, y / 2) : (Yf(x, y / 2) + Yf(x, y / 2 + 1)) / 2.; }\n"
			"vec2 past(vec2 q, float k) { vec2 full = vec2(size) * 4., u = (q + .5) * k / full; return u + (vec2(0., at.y) - texture(t1, u).xy) / full; }\n";
		pBoth = program(common + cubic() + "float moved(ivec2 p) { vec2 v = texture(t1, (vec2(p) + .5) / (vec2(size) * 4.)).xy; return sharp(t2, vec2(p) - v + vec2(0., at.y)); }\n" + outs(1) + "void main() { ivec2 p = ivec2(gl_FragCoord.xy); float b = base(p.x, p.y), m = moved(p), s = texture(t2, (gl_FragCoord.xy + vec2(0., at.y)) / (vec2(size) * 4.)).r; o0 = vec4(m, s, abs(b - m) - abs(b - s), b); }");   // moved, still, which fits
		S s = "uniform sampler2D t6, t7; uniform ivec2 size; uniform vec4 at;\n" + outs(1) + "void main() { ivec2 p = ivec2(gl_FragCoord.xy); vec4 v = texelFetch(t6, p, 0); float d = 0.;\n"   // 5x5 mean in 9 reads
			"for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) d += texture(t6, (gl_FragCoord.xy + vec2(i, j) * 1.5) / (vec2(size) * 4.)).b * (i == 0 ? 1. : 2.) * (j == 0 ? 1. : 2.) / 25.;\n"
			"float a = 1. / (1. + exp(-80. * (d - .02))), y = mix(v.r, v.g, a); vec2 q = (texelFetch(t7, ivec2(p.x, p.y / 2), 0).rg + texelFetch(t7, ivec2(p.x, min((p.y + 1) / 2, size.y * 2 - 1)), 0).rg) / 2.;\n"
			"y = mix(y, v.a, q.g * smoothstep(.3, .6, abs(v.a - y) / max(abs(q.r), .01))); o0 = at.x > .5 ? vec4(y, a, v.a, 0.) : vec4(v.a, 0., v.a, 0.); }";
		pPrev = program(s);
		pText = program(common + "uniform sampler2D t7;\n" + outs(1) + "void main() { ivec2 p = ivec2(gl_FragCoord.xy); float m = 0.; for (int j = -2; j <= 2; j++) for (int i = -3; i <= 3; i++) m += Yf(clamp(p.x + 2 * i, 0, size.x * 4 - 1), p.y + 2 * j) / 35.;\n"
			"float d = Yf(p.x, p.y) - m, a = at.y > .5 ? texelFetch(t7, p, 0).r : 0., k = abs(a); o0 = vec4(mix(a, d, .05), smoothstep(.08, .16, k) * (1. - smoothstep(.35, .7, abs(d - a) / max(k, .01))), 0., 0.); }");   // average detail, is it here now
		pRough = program("uniform sampler2D t7;\n" + outs(1) + "void main() { ivec2 p = ivec2(gl_FragCoord.xy); float r = 0.; for (int i = 0; i < 4; i++) { vec4 v = texelFetch(t7, ivec2(p.x * 4 + i, p.y * 2), 0); r += abs(v.b - v.r) / 4.; } o0 = vec4(r); }");
		pDrop = program("uniform sampler2D t8; uniform ivec2 size; uniform vec4 at;\n" + outs(1) + "ivec2 p = ivec2(gl_FragCoord.xy);\nfloat r(int l) { float s = 0.; for (int i = -1; i <= 1; i++) s += texelFetch(t8, ivec2(clamp(p.x + i, 0, size.x - 1), clamp(l, 0, size.y * 2 - 1)), 0).r / 3.; return s; }\n"
			"float around(int l) { l = clamp(l, 0, size.y * 2 - 1); return (r(l - 1) + r(l) + r(l + 1)) / 3.; }\nvoid main() { o0 = vec4(at.x * clamp((r(p.y) - 1.3 * min(min(around(p.y - 5), around(p.y + 5)), min(around(p.y - 11), around(p.y + 11))) - .025) / .06, 0., 2.)); }");
		auto list = [&](int c) { S o = "vec4[" + n(TAPS) + "]("; for (int k = 0; k < TAPS; k++) { o += k ? ", vec4(" : "vec4("; for (int i = 0; i < 4; i++) o += (i ? ", " : "") + std::to_string(ear[k][2 * i + c]); o += ")"; } return o + ")"; };
		const S lines = "ivec2 p = ivec2(gl_FragCoord.xy), z = ivec2(size.x * 4, size.y * 2) - 1;\n";       // t7: the last picture, 0, this field drawn plainly (even rows are its own lines)
		pLoud = program("uniform sampler2D t7; uniform ivec2 size; uniform vec4 at;\n" + outs(1) + "const vec4 A[" + n(TAPS) + "] = " + list(0) + ", B[" + n(TAPS) + "] = " + list(1) + ";\nvoid main() { " + lines + "float r[16];\n"
			"for (int i = 0; i < 16; i++) { int x = clamp(p.x * 4 + i - 6, 0, z.x); vec4 v = texelFetch(t7, ivec2(x, p.y * 2), 0); if (at.x > .5) r[i] = v.b - v.r; else { float m = 0.; for (int j = -2; j <= 2; j++) m += texelFetch(t7, ivec2(x, clamp(p.y + j, 0, z.y) * 2), 0).b / 5.; r[i] = v.b - m; } }\n"
			"vec4 e = vec4(0.); for (int i = 0; i < 4; i++) { vec4 a = vec4(0.), b = vec4(0.); for (int j = 0; j < " + n(TAPS) + "; j++) { a += A[j] * r[i + j]; b += B[j] * r[i + j]; } e += sqrt(a * a + b * b + 1e-6) / 4.; } o0 = vec4(max(max(e.x, e.y), max(e.z, e.w))); }");
		pDash = program("uniform sampler2D t8; uniform ivec2 size;\n" + outs(1) + "float e(ivec2 p) { return texelFetch(t8, ivec2(p.x, clamp(p.y, 0, size.y * 2 - 1)), 0).r; }\nvoid main() { ivec2 p = ivec2(gl_FragCoord.xy); float q = min(min(e(p - ivec2(0, 9)), e(p - ivec2(0, 4))), min(e(p + ivec2(0, 4)), e(p + ivec2(0, 9)))); o0 = vec4(1. / (1. + exp(-(" + std::to_string(hear[0]) + " * (e(p) - 1.2 * q) + " + std::to_string(hear[1] - 1) + ")))); }");
		pGood = program("uniform sampler2D t8; uniform ivec2 size;\n" + outs(1) + "float e(ivec2 p) { return texelFetch(t8, ivec2(clamp(p.x, 0, size.x - 1), p.y), 0).r; }\nvoid main() { ivec2 p = ivec2(gl_FragCoord.xy); float a = e(p); vec2 g = 1.02 - vec2(max(a, max(e(p - ivec2(1, 0)), e(p + ivec2(1, 0)))), a); o0 = vec4(g * g * g, 0., 0.); }");
		pFixY = program("uniform sampler2D t7, t8; uniform ivec2 size;\n" + outs(1) + "void main() { " + lines + "int l = p.y / 2; float h = p.y % 2 == 1 ? .5 : 0., a = 0., b = 0.; for (int d = -5; d <= 5; d++) { int y = clamp(l + d, 0, z.y); float w = exp(-abs(float(d) - h) / .9) * texelFetch(t8, ivec2(p.x / 4, y), 0).r; a += w * texelFetch(t7, ivec2(p.x, y * 2), 0).b; b += w; } o0 = vec4(a / b); }");
		pFixC = program(common + "uniform sampler2D t8;\n" + outs(1) + "void main() { " + lines + "vec2 a = vec2(0.); float b = 0.; for (int d = -5; d <= 5; d++) { int y = clamp(p.y + d, 0, z.y); float w = exp(-abs(float(d)) / .9) * texelFetch(t8, ivec2(p.x / 2, y), 0).g; a += w * Cf(p.x, y); b += w; } o0 = vec4(a / b, 0., 0.); }");
		s = common + "uniform sampler2D t7;\n" + outs(8) + "void main() { ivec2 p = ivec2(gl_FragCoord.xy), q = p * 4; int l = p.y * 2;\n#define ROW(y) vec4(Yf(q.x, y), Yf(q.x + 1, y), Yf(q.x + 2, y), Yf(q.x + 3, y))\no0 = ROW(l); o1 = ROW(l + 1); o2 = vec4(Cf(p.x * 2, l), Cf(p.x * 2 + 1, l)); o3 = vec4(Cf(p.x * 2, l + 1), Cf(p.x * 2 + 1, l + 1));\n#define OLD(i, j) texelFetch(t7, q + ivec2(i, j), 0).r\n";
		for (int r = 0; r < 4; r++) { S y = n(r); s += "o" + n(4 + r) + " = vec4(OLD(0, " + y + "), OLD(1, " + y + "), OLD(2, " + y + "), OLD(3, " + y + "));\n"; }
		pPack[0] = program(s + "}"); s = common + "uniform sampler2D t7, t8, t9, t10;\n" + outs(7) + "void main() { ivec2 p = ivec2(gl_FragCoord.xy), q = p * 2; int l = p.y * 2; vec2 f = vec2(size) * 2.;\n"
			"#define OLD(i, j) mix(texture(t3, past(vec2(q + ivec2(i, j)), 2.)).rg, texture(t3, (vec2(q + ivec2(i, j)) + .5 + vec2(0., at.y / 2.)) / f).rg, texture(t7, (vec2(q + ivec2(i, j)) + .5) / f).g)\n";
		for (int r = 0; r < 2; r++) { S y = n(r); s += "o" + y + " = at.x > .5 ? vec4(OLD(0, " + y + "), OLD(1, " + y + ")) : vec4(Cf(q.x, l + " + y + "), Cf(q.x + 1, l + " + y + "));\n"; }
		pPack[1] = program(s + "vec2 u = past(vec2(p), 4.); o2 = at.x > .5 ? texture(t4, u) : vec4(0.); o3 = at.x > .5 ? texture(t5, u) : vec4(0.); vec2 c = (vec2(p) + .5) / vec2(size); o4 = vec4(at.z, texture(t1, c).z, at.x, 0.);\n"
			"vec4 m = vec4(0.); for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) { ivec2 e = p * 4 + ivec2(i, j); vec4 v = texelFetch(t7, e, 0); float w = texelFetch(t10, e, 0).r; m += vec4(v.g * at.x, abs(v.b - v.r), abs(w - v.r), w - v.b) / 16.; } o5 = vec4(texelFetch(t9, ivec2(p.x, l), 0).r, texelFetch(t9, ivec2(p.x, l + 1), 0).r, m.xy); o6 = vec4(texelFetch(t8, ivec2(p.x, l), 0).r, texelFetch(t8, ivec2(p.x, l + 1), 0).r, m.zw); }");
		pFirst = layer(IN, 3, false, false); pMid = layer(T, 3, false, false); pSkip = layer(T, 3, true, false); pLast = layer(T, 1, false, true);
		S o; for (int k = 0; k < 4; k++) o += "uniform sampler2D t" + n(6 + k) + ";\n";
		// t6..t9: corrections, t10..t13: switches, t14: dropouts, t15: the last picture as chosen
		const S sw = o + "uniform sampler2D t10, t11, t12, t13, t14, t15;\nfloat D(int x, int l) { return texelFetch(t14, ivec2(x, l), 0).r; }\nfloat gate(float o, float d) { return at.x / (1. + exp(-(o + " + std::to_string(pull[0]) + " * d + " + std::to_string(pull[1]) + "))); }\n"
			"float E(int x, int l) { return texelFetch(t3, ivec2(x, l), 0).r; }\nfloat mend(float o, float e) { return 1. / (1. + exp(-(o + " + std::to_string(hear[2]) + " * e + " + std::to_string(hear[3]) + "))); }\n";   // here t2: the patch from good lines, t3: dashes, t4: its switch
		pY = program(common + sw + outs(1) + "void main() { ivec2 p = ivec2(gl_FragCoord.xy), c = p / 4; int r = p.y % 4, l = c.y * 2; vec4 v = r == 0 ? texelFetch(t6, c, 0) : r == 1 ? texelFetch(t7, c, 0) : r == 2 ? texelFetch(t8, c, 0) : texelFetch(t9, c, 0), g = r == 0 ? texelFetch(t10, c, 0) : r == 1 ? texelFetch(t11, c, 0) : r == 2 ? texelFetch(t12, c, 0) : texelFetch(t13, c, 0);\n"
			"float d = r == 0 ? D(c.x, l) : r == 1 ? max(D(c.x, l), D(c.x, l + 1)) : r == 2 ? D(c.x, l + 1) : max(D(c.x, l + 1), D(c.x, c.y == size.y - 1 ? l : l + 2)); vec4 q = texelFetch(t15, p, 0);\n"
			"float e = r == 0 ? E(c.x, l) : r == 1 ? max(E(c.x, l), E(c.x, l + 1)) : r == 2 ? E(c.x, l + 1) : max(E(c.x, l + 1), E(c.x, c.y == size.y - 1 ? l : l + 2)); float own = mix(q.b, texelFetch(t2, p, 0).r, mend(texelFetch(t4, c, 0)[r], e)); o0 = vec4(clamp(mix(own + v[p.x % 4], q.r, gate(g[p.x % 4], d)), 0., 1.)); }");
		pU = program(common + sw + outs(1) + "void main() { ivec2 p = ivec2(gl_FragCoord.xy), c = p / 2; bool b = p.y % 2 == 1, a = p.x % 2 == 1; vec4 v = b ? texelFetch(t7, c, 0) : texelFetch(t6, c, 0), q = b ? texelFetch(t9, c, 0) : texelFetch(t8, c, 0), g = texelFetch(t10, c, 0); vec2 own = mix(Cf(p.x, p.y), texelFetch(t2, p, 0).rg, mend(texelFetch(t4, c, 0)[b ? 2 : 0], E(c.x, p.y))); o0 = vec4(clamp(mix(own + (a ? v.zw : v.xy), a ? q.zw : q.xy, gate(g[(b ? 2 : 0) + (a ? 1 : 0)], D(c.x, p.y))), -.65, .65), 0., 0.); }");
		pM = program(o + outs(2) + "void main() { ivec2 p = ivec2(gl_FragCoord.xy); o0 = tanh(texelFetch(t6, p, 0)); o1 = tanh(texelFetch(t7, p, 0)); }");
		pRgb = program("uniform sampler2D t2, t3; uniform ivec2 size; uniform vec4 at;\n" + outs(1) + "void main() { vec2 f = vec2(size) * 4., u = (gl_FragCoord.xy - vec2(0., at.w)) / f; float y = texture(t2, u).r; vec2 c = texture(t3, u).rg; o0 = vec4(clamp(vec3(y + 1.14 * c.y, y - .395 * c.x - .581 * c.y, y + 2.032 * c.x), 0., 1.), 1.); }");
		if (!pPack[0] || !pPack[1] || !pBoth || !pPrev || !pRough || !pDrop || !pLoud || !pDash || !pGood || !pFixY || !pFixC || !pText || !pFirst || !pMid || !pSkip || !pLast || !pY || !pU || !pM || !pRgb) return false;
		GenFramebuffers(1, &fbo); H = 0; bool good = sized(480) && !GetError(); if (!good) fprintf(stderr, "ai: this graphics driver can't run it\n"); return ok = good;
	}
	bool sized(int h) {
		if (h == H) return true;
		if (H) { for (GLuint t : {field, vec, both, prev, rough, drop, loud, dash, good, fixY, fixC, text[0], text[1]}) DeleteTextures(1, &t); DeleteTextures(IN, pack); DeleteTextures(OUT, out); DeleteTextures(2, Y); DeleteTextures(2, U); DeleteTextures(2, M[0]); DeleteTextures(2, M[1]); DeleteTextures(RING, rgb); for (auto &v : a) { DeleteTextures(v.size(), v.data()); v.clear(); } }
		H = h; int w = W / 4, g = h / 4; field = texture(W, h / 2, GL_RGBA8, false); vec = texture(W / 8, h / 8, GL_RGBA16F, true); for (auto &t : pack) t = texture(w, g, GL_RGBA16F, false);
		for (auto &t : out) t = texture(w, g, GL_RGBA16F, false);
		both = texture(W, h, GL_RGBA16F, true); prev = texture(W, h, GL_RGBA16F, true); rough = texture(w, h / 2, GL_R16F, false); drop = texture(w, h / 2, GL_R16F, false);
		loud = texture(w, h / 2, GL_R16F, false); dash = texture(w, h / 2, GL_R16F, false); good = texture(w, h / 2, GL_RG16F, false); fixY = texture(W, h, GL_R16F, false); fixC = texture(W / 2, h / 2, GL_RG16F, false); for (auto &t : text) t = texture(W, h / 2, GL_RG16F, false);
		for (int k = 0; k < 2; k++) { Y[k] = texture(W, h, GL_R16F, true); U[k] = texture(W / 2, h / 2, GL_RG16F, true); for (auto &t : M[k]) t = texture(w, g, GL_RGBA16F, true); for (int j = 0; j < T; j++) a[k].push_back(texture(w, g, GL_RGBA16F, false)); }
		for (int k = 0; k < RING; k++) { rgb[k] = texture(W, h, GL_RGBA8, true); made[k] = 0; }
		done = 0; return target({out[0], out[1], out[2], out[3]}, w, g) && target({Y[0]}, W, h) && target({U[0]}, W / 2, h / 2);
	}
	bool target(std::vector<GLuint> t, int w, int h) {
		static const GLenum D[8] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2, GL_COLOR_ATTACHMENT3, GL_COLOR_ATTACHMENT4, GL_COLOR_ATTACHMENT5, GL_COLOR_ATTACHMENT6, GL_COLOR_ATTACHMENT7};
		BindFramebuffer(GL_FRAMEBUFFER, fbo); for (size_t k = 0; k < 8; k++) FramebufferTexture2D(GL_FRAMEBUFFER, D[k], GL_TEXTURE_2D, k < t.size() ? t[k] : 0, 0);
		DrawBuffers(t.size(), D); Viewport(0, 0, w, h); return CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
	}
	void tex(int unit, GLuint t) { ActiveTexture(GL_TEXTURE0 + unit); BindTexture(GL_TEXTURE_2D, t); }
	void go() { Begin(GL_TRIANGLES); Vertex2f(-1, -1); Vertex2f(3, -1); Vertex2f(-1, 3); End(); }
	// one field: px holds its h/2 lines (ARGB), v the motion since the field before (4 floats per 8x8 pixels; the third is the speed) or nothing
	void run(uint64_t id, const uint32_t *px, int h, int shift, float snr, const std::vector<float> &v, bool follows) {
		State keep(*this); if (!sized(h)) return;
		uint32_t bits; memcpy(&bits, &snr, 4); if ((bits >> 23 & 255) == 255) snr = 0;   // not a number would stay in its memory for good (isnan doesn't work with -ffast-math)
		bool has = follows && done; int w = W / 4, g = h / 4, o = side, z = !side; std::vector<float> m(W / 8 * (h / 8) * 4, 0.f); if (v.size() == m.size()) m = v;
		for (size_t k = 0; k < m.size(); k += 4) m[k + 2] = std::sqrt(m[k] * m[k] + m[k + 1] * m[k + 1]) / 32;
		tex(0, field); TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, h / 2, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, px); tex(1, vec); TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, W / 8, h / 8, 0, GL_RGBA, GL_FLOAT, m.data());
		auto use = [&](GLuint p) { UseProgram(p); Uniform2i(GetUniformLocation(p, "size"), w, g); Uniform4f(GetUniformLocation(p, "at"), has, has ? shift - oldshift : 0, snr / 40, shift); };
		auto inputs = [&] { tex(0, field); tex(1, vec); tex(2, Y[o]); tex(3, U[o]); tex(4, M[o][0]); tex(5, M[o][1]); };
		inputs(); target({both}, W, h); use(pBoth); go(); tex(6, both);
		tex(7, text[o]); target({text[z]}, W, h / 2); use(pText); Uniform4f(GetUniformLocation(pText, "at"), 0, done > 0, 0, 0); go(); tex(7, text[z]); target({prev}, W, h); use(pPrev); go(); tex(7, prev); target({rough}, w, h / 2); use(pRough); go(); tex(8, rough); target({drop}, w, h / 2); use(pDrop); go(); tex(9, drop);
		target({loud}, w, h / 2); use(pLoud); go(); tex(8, loud); target({dash}, w, h / 2); use(pDash); go(); tex(8, dash); target({good}, w, h / 2); use(pGood); go(); tex(8, good); target({fixY}, W, h); use(pFixY); go(); target({fixC}, W / 2, h / 2); use(pFixC); go(); tex(8, dash); tex(10, fixY);
		target(std::vector<GLuint>(pack, pack + 8), w, g); use(pPack[0]); go(); target(std::vector<GLuint>(pack + 8, pack + IN), w, g); use(pPack[1]); go();
		size_t u = 0;
		for (int l = 0; l < L; l++) {
			bool skip = l && l % 2 == 0; GLuint p = !l ? pFirst : skip ? pSkip : pMid; auto &to = a[l & 1], &from = a[!(l & 1)]; for (int k = 0; k < (l ? T : IN); k++) tex(k, l ? from[k] : pack[k]);
			use(p); for (int q = 0; q < T / 4; q++) { target({to[q * 4], to[q * 4 + 1], to[q * 4 + 2], to[q * 4 + 3]}, w, g); if (skip) Uniform2i(GetUniformLocation(p, "first"), q, 0); BindBufferBase(GL_UNIFORM_BUFFER, 0, ub[u++]); go(); }
		}
		for (int k = 0; k < T; k++) tex(k, a[(L - 1) & 1][k]);
		use(pLast); for (int q = 0; q < OUT / 4; q++) { target(std::vector<GLuint>(out + q * 4, out + q * 4 + 4), w, g); BindBufferBase(GL_UNIFORM_BUFFER, 0, ub[u++]); go(); }
		inputs(); for (int k = 0; k < 4; k++) { tex(6 + k, out[k]); tex(10 + k, out[8 + k]); } tex(14, drop); tex(15, prev); tex(2, fixY); tex(3, dash); tex(4, out[13]);
		target({Y[z]}, W, h); use(pY); go(); tex(6, out[4]); tex(7, out[5]); tex(8, pack[8]); tex(9, pack[9]); tex(10, out[12]); tex(2, fixC); target({U[z]}, W / 2, h / 2); use(pU); go(); tex(6, out[6]); tex(7, out[7]); target({M[z][0], M[z][1]}, w, g); use(pM); go();
		tex(2, Y[z]); tex(3, U[z]); target({rgb[id % RING]}, W, h); use(pRgb); go(); made[id % RING] = id; side = z; oldshift = shift; done = id;
	}
	float speed() {                                     // milliseconds per field, the middle of several tries
		std::vector<uint32_t> px(W * 240, 0xff808080u); std::vector<double> t; for (int k = 0; k < 24; k++) { double s = now(); run(k + 1, px.data(), 480, k & 1, 30, {}, true); Finish(); s = now() - s; if (k > 8 || (k == 2 && s > .03)) t.push_back(s); if (k == 2 && s > .03) break; }   // hopeless: don't keep the user waiting
		std::sort(t.begin(), t.end()); done = 0; for (auto &m : made) m = 0; return ms = t[t.size() / 2] * 1e3;
	}
};
