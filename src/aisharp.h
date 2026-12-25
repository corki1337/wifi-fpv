// SPDX-License-Identifier: MIT
// Draws the clean picture one and a half times larger with sharp edges. A small network looks at every 2x2 pixels and decides how much
// to use of each of 24 filters (sharpen across an edge, smooth along it...). It also keeps its last picture, moves it with the scene and
// mixes it in where it agrees with the new one: fine detail stays calm instead of crawling. The old may never leave the range of the new
// one's neighbours, so a mistake doesn't stay.
// Where that is too slow, an ordinary sharpening filter does what it can.
// Colour comes four times coarser. Where it changes together with brightness, its edge is moved onto the sharp edge of the brightness.
struct AiSharp {
	static constexpr int K = 24, C = 32, R = 5, EX = 12 /* what the memory adds to its input */, RING = AiNet::RING; typedef std::string S; static S n(int k) { return std::to_string(k); }
	AiNet *g = nullptr; bool ok = false, net = false; int H = 0; float ms = 0, m = 0, mix[3] = {}; uint64_t made[RING] = {}, last = 0; bool turn = false;
	GLuint pCell = 0, pFirst = 0, pMid = 0, pLast = 0, pDraw = 0, pShow = 0, pPlain = 0, pSoft = 0, pTint = 0, pMove = 0, pDiff = 0, pFar = 0, tint[2] = {}, cell = 0, diff[3] = {}, far[2] = {}, old = 0, hist[2] = {}, a[2][C / 4] = {}, c[12] = {}, row[3] = {}, rgb[RING] = {}; std::vector<GLuint> ub;

	bool load(AiNet &from, const std::string &file) {      // from: the network whose picture gets sharpened
		g = &from; ok = net = false; H = 0; if (!g->ok) return false;
		AiNet::State keep(*g); while (g->GetError()) {}
		const S at = "uniform ivec2 size; uniform vec4 at; uniform sampler2D t8, t9, t10;\nfloat Y(ivec2 p) { ivec2 z = textureSize(t8, 0); p = clamp(p, ivec2(0), z - 1); return texelFetch(t8, ivec2(p.x, max(p.y - int(at.w), 0)), 0).r; }\n"
			"vec4 show(float y) { vec2 u = (gl_FragCoord.xy / 1.5 - vec2(0., at.w)) / vec2(textureSize(t8, 0)); vec4 k = texture(t10, u); vec2 c = texture(t9, u).rg + k.rg * (y - k.b); return vec4(clamp(vec3(y + 1.14 * c.y, y - .395 * c.x - .581 * c.y, y + 2.032 * c.x), 0., 1.), 1.); }\n";
		S s = at + AiNet::outs(1) + "void main() { vec2 q = gl_FragCoord.xy / 1.5 - .5; ivec2 b = ivec2(floor(q)); vec3 v = vec3(0.), w = vec3(0.); float lo = 1., hi = 0.;\n#define CUBIC(t) (t < 1. ? (1.5 * t - 2.5) * t * t + 1. : t < 2. ? ((-.5 * t + 2.5) * t - 4.) * t + 2. : 0.)\n"
			"for (int j = -2; j <= 3; j++) for (int i = -2; i <= 3; i++) { ivec2 p = b + ivec2(i, j); vec2 d = abs(vec2(p) - q); float y = Y(p), r = dot(d, d); vec3 k = vec3(CUBIC(d.x) * CUBIC(d.y), exp(-r / .57), exp(-r / 4.3)); v += k * y; w += k; if (max(d.x, d.y) < 1.5) { lo = min(lo, y); hi = max(hi, y); } }\n"
			"v /= w; float d = (v.y - v.z) * 1.6 * clamp((at.z * 40. - 6.) / 18., .35, 1.); o0 = show(clamp(v.x + .1 * tanh(d / .1), lo - .03, hi + .03)); }";
		pSoft = g->program(at + AiNet::outs(1) + "void main() { ivec2 p = ivec2(gl_FragCoord.xy); vec2 v = vec2(0.); for (int i = -4; i <= 4; i++) v += vec2(texture(t8, (vec2(p.x + i, p.y) * 2. + 1.) / vec2(textureSize(t8, 0))).r, 1.) * exp(-float(i * i) / 3.645); o0 = vec4(v.x / v.y); }");   // brightness as soft as colour
		pTint = g->program(at + AiNet::outs(1) + "void main() { ivec2 p = ivec2(gl_FragCoord.xy), z = textureSize(t9, 0); vec3 m = vec3(0.); vec2 yc = vec2(0.); float yy = 0., o = texelFetch(t10, p, 0).r;\n"
			"for (int j = -2; j <= 2; j++) for (int i = -3; i <= 3; i++) { ivec2 q = clamp(p + ivec2(i, j), ivec2(0), z - 1); float y = texelFetch(t10, q, 0).r - o; vec2 c = texelFetch(t9, q, 0).rg; m += vec3(y, c); yc += y * c; yy += y * y; }\n"
			"m /= 35.; o0 = vec4(clamp((yc / 35. - m.x * m.yz) / (yy / 35. - m.x * m.x + .002), -1., 1.), o, 0.); }");
		if (!(pPlain = g->program(s)) || !pSoft || !pTint || !sized(480) || g->GetError()) return false;
		ok = true; std::ifstream f(file, std::ios::binary); char mg[4]; int32_t d[3]; if (!f.read(mg, 4) || memcmp(mg, "FPT4", 4) || !f.read((char *)d, 12) || d[0] != K || d[1] != C || d[2] != R || !f.read((char *)&m, 4) || !f.read((char *)mix, 12)) return ok;
		std::vector<std::vector<float>> all; auto half = [&](size_t c) { std::vector<uint16_t> h(c); f.read((char *)h.data(), c * 2); std::vector<float> o(c); for (size_t k = 0; k < c; k++) o[k] = AiNet::f16(h[k]); return o; };
		for (int l = 0; l < 4; l++) {
			const int in = l ? C : 5 + EX, k = l < 3 ? 9 : 1, o = l < 3 ? C : K + 9, pad = l ? C : 20; std::vector<float> w = half(size_t(o) * in * k), b = half(o);
			for (int q = 0; q * 16 < o; q++) {
				std::vector<float> u(size_t(pad) * k * 16 + 16, 0.f);   // four textures out, weights as 4x4 matrices
				for (int oo = 0; oo < 16 && q * 16 + oo < o; oo++) { u[u.size() - 16 + oo] = b[q * 16 + oo]; for (int i = 0; i < in; i++) for (int j = 0; j < k; j++) u[(size_t(oo / 4 * (pad / 4) + i / 4) * k + j) * 16 + i % 4 * 4 + oo % 4] = w[(size_t(q * 16 + oo) * in + i) * k + j]; }
				all.push_back(u);
			}
		}
		std::vector<float> plain;                              // the first filter alone: plain enlarging
		for (int q = 0; q < 3; q++) { all.push_back(half(size_t(3) * R * R * (K + 1) * 4)); for (int k = 0; k < 3 * R * R; k++) plain.insert(plain.end(), &all.back()[k * (K + 1) * 4], &all.back()[k * (K + 1) * 4] + 4); }
		all.push_back(plain);
		if (!f) return ok;
		ub.assign(all.size(), 0); g->GenBuffers(ub.size(), ub.data()); for (size_t k = 0; k < ub.size(); k++) { g->BindBuffer(GL_UNIFORM_BUFFER, ub[k]); g->BufferData(GL_UNIFORM_BUFFER, all[k].size() * 4, all[k].data(), GL_STATIC_DRAW); }
		const S inside = "ivec2 inside(ivec2 q) { return ivec2(q.x < 0 ? -1 - q.x : q.x >= size.x ? 2 * size.x - 1 - q.x : q.x, q.y < 0 ? -1 - q.y : q.y >= size.y ? 2 * size.y - 1 - q.y : q.y); }\n", RR = n(R * R);
		pCell = g->program(at + AiNet::outs(1) + "void main() { ivec2 p = ivec2(gl_FragCoord.xy) * 2; o0 = vec4(Y(p), Y(p + ivec2(1, 0)), Y(p + ivec2(0, 1)), Y(p + 1)); }");
		pMove = g->program("uniform sampler2D t0, t1; uniform vec4 at;\n" + AiNet::cubic() + AiNet::outs(1) + "void main() { o0 = vec4(at.y > .5 ? sharp(t0, gl_FragCoord.xy - .5 - 1.5 * texture(t1, gl_FragCoord.xy / vec2(textureSize(t0, 0))).xy) : 0.); }");
		// at.y: has a last picture. How far it is from the plainly enlarged new one, for all 3x3 pixels; then on average around, with and without sign
		pDiff = g->program("layout(std140) uniform K { vec4 w[" + n(9 * R * R) + "]; }; uniform ivec2 size; uniform vec4 at; uniform sampler2D t0, t1;\n" + inside + AiNet::outs(3) + "void main() { ivec2 p = ivec2(gl_FragCoord.xy); float d[9]; for (int k = 0; k < 9; k++) d[k] = 0.;\n"
			"for (int i = 0; i < " + RR + "; i++) { vec4 v = texelFetch(t0, inside(p + ivec2(i % " + n(R) + ", i / " + n(R) + ") - " + n(R / 2) + "), 0); for (int k = 0; k < 9; k++) d[k] += dot(w[k * " + RR + " + i], v); }\n"
			"float a = 0., b = 0.; for (int k = 0; k < 9; k++) { d[k] = at.y * (texelFetch(t1, p * 3 + ivec2(k % 3, k / 3), 0).r - d[k]); a += abs(d[k]) / 9.; b += d[k] / 9.; } o0 = vec4(at.z, d[0], d[1], d[2]); o1 = vec4(d[3], d[4], d[5], d[6]); o2 = vec4(d[7], d[8], a, b); }");
		pFar = g->program("uniform ivec2 size; uniform vec4 at; uniform sampler2D t0;\n" + inside + AiNet::outs(2) + "void main() { ivec2 p = ivec2(gl_FragCoord.xy); float a = 0., b = 0.; for (int j = -2; j <= 2; j++) for (int i = -2; i <= 2; i++) { vec4 v = texelFetch(t0, inside(p + ivec2(i, j)), 0); b += v.w / 25.; if (abs(i) < 2 && abs(j) < 2) a += v.z / 9.; } o0 = vec4(texelFetch(t0, p, 0).xy, a, abs(b)); o1 = vec4(at.y, 0., 0., 0.); }");
		pFirst = g->layer(5, 3, false, false); pMid = g->layer(C / 4, 3, false, false); pLast = g->layer(C / 4, 1, false, true);
		s = "layout(std140) uniform K { vec4 w[" + n(3 * R * R * (K + 1)) + "]; }; uniform ivec2 size;\n" + AiNet::outs(1); for (int k = 0; k <= K / 4; k++) s += "uniform sampler2D t" + n(k) + ";\n";
		s += "void main() { ivec2 p = ivec2(gl_FragCoord.xy); float c[" + n(K + 1) + "]; vec4 v; vec3 r = vec3(0.); c[0] = 1.;\n"; for (int k = 0; k < K / 4; k++) { s += "v = 2. * tanh(texelFetch(t" + n(k) + ", p, 0));"; for (int j = 0; j < 4; j++) s += " c[" + n(1 + 4 * k + j) + "] = v[" + n(j) + "];"; s += "\n"; }
		s += "for (int i = 0; i < " + n(R * R) + "; i++) { ivec2 q = p + ivec2(i % " + n(R) + ", i / " + n(R) + ") - " + n(R / 2) + "; q = ivec2(q.x < 0 ? -1 - q.x : q.x >= size.x ? 2 * size.x - 1 - q.x : q.x, q.y < 0 ? -1 - q.y : q.y >= size.y ? 2 * size.y - 1 - q.y : q.y); v = texelFetch(t" + n(K / 4) + ", q, 0);\n";
		for (int o = 0; o < 3; o++) { S b = "w[" + n(o * R * R * (K + 1)) + " + i * " + n(K + 1); s += "{ vec4 e = " + b + "]; for (int k = 1; k <= " + n(K) + "; k++) e += c[k] * " + b + " + k]; r[" + n(o) + "] += dot(e, v); }\n"; }
		pDraw = g->program(s + "}\no0 = vec4(r, 0.); }");
		s = at + AiNet::outs(2); for (int k = 0; k < 8; k++) s += "uniform sampler2D t" + n(k) + ";\n";      // t0..t2: drawn, t3..t5: switches for the old picture, t6: how far it is, t7: the old picture
		pShow = g->program(s + "void main() { ivec2 q = ivec2(gl_FragCoord.xy), p = q / 3, i = q % 3, l = 2 * p + i / 2 - 1, h = 2 * p + (i + 1) / 2 + 1; int k = i.y * 3 + i.x; float y = (i.y == 0 ? texelFetch(t0, p, 0) : i.y == 1 ? texelFetch(t1, p, 0) : texelFetch(t2, p, 0))[i.x], lo = 1., hi = 0.;\n"
			"for (int b = l.y; b <= h.y; b++) for (int a = l.x; a <= h.x; a++) { float v = Y(ivec2(a, b)); lo = min(lo, v); hi = max(hi, v); } lo -= at.x; hi += at.x; y = clamp(y, lo, hi);\n"   // no halos
			"float g = at.y / (1. + exp(-(" + std::to_string(mix[0]) + " - " + std::to_string(mix[1]) + " * max(texelFetch(t6, p, 0).z - .008, 0.) + (k < 4 ? texelFetch(t3, p, 0) : k < 8 ? texelFetch(t4, p, 0) : texelFetch(t5, p, 0))[k % 4])));\n"
			"y += g * (clamp(texelFetch(t7, q, 0).r, lo - " + std::to_string(mix[2]) + ", hi + " + std::to_string(mix[2]) + ") - y); o0 = show(y); o1 = vec4(clamp(y, 0., 1.)); }");
		net = pCell && pMove && pDiff && pFar && pFirst && pMid && pLast && pDraw && pShow && !g->GetError(); return ok;
	}
	bool sized(int h) {
		if (h == H) return true;
		if (H) { g->DeleteTextures(1, &cell); g->DeleteTextures(1, &old); g->DeleteTextures(2, hist); g->DeleteTextures(3, diff); g->DeleteTextures(2, far); g->DeleteTextures(2, tint); g->DeleteTextures(C / 4, a[0]); g->DeleteTextures(C / 4, a[1]); g->DeleteTextures(12, c); g->DeleteTextures(3, row); g->DeleteTextures(RING, rgb); }
		H = h; const int w = W / 2, q = h / 2; for (auto *v : {&cell, &diff[0], &diff[1], &diff[2], &far[0], &far[1], &row[0], &row[1], &row[2]}) *v = g->texture(w, q, GL_RGBA16F, false);
		for (auto *v : {&old, &hist[0], &hist[1]}) *v = g->texture(W * 3 / 2, h * 3 / 2, GL_R16F, false);
		last = 0; for (auto &t : tint) t = g->texture(w, q, GL_RGBA16F, true);
		for (auto &v : a) for (auto &t : v) t = g->texture(w, q, GL_RGBA16F, false);
		for (auto &t : c) t = g->texture(w, q, GL_RGBA16F, false);
		for (int k = 0; k < RING; k++) { rgb[k] = g->texture(W * 3 / 2, h * 3 / 2, GL_RGBA8, true); made[k] = 0; }
		return g->target({rgb[0]}, W * 3 / 2, h * 3 / 2);
	}
	void run(uint64_t id, int h, int shift, float snr, bool follows) {   // right after the other network's run(): takes its newest picture
		if (!ok) return;
		AiNet::State keep(*g); if (!sized(h)) return;
		if (!(snr > -20 && snr < 80)) snr = 0;
		const int w = W / 2, q = h / 2, z = g->side; const bool has = net && follows && last && last + 1 == id; auto use = [&](GLuint p) { g->UseProgram(p); g->Uniform2i(g->GetUniformLocation(p, "size"), w, q); g->Uniform4f(g->GetUniformLocation(p, "at"), m, has, snr / 40, shift); };
		g->tex(8, g->Y[z]); g->tex(9, g->U[z]);
		if (net) {
			g->tex(0, hist[turn]); g->tex(1, g->vec); g->target({old}, W * 3 / 2, h * 3 / 2); use(pMove); g->go();
			g->target({cell}, w, q); use(pCell); g->go(); g->tex(0, cell); g->tex(1, old); g->target({diff[0], diff[1], diff[2]}, w, q); use(pDiff); g->BindBufferBase(GL_UNIFORM_BUFFER, 0, ub.back()); g->go();
			g->tex(0, diff[2]); g->target({far[0], far[1]}, w, q); use(pFar); g->go(); size_t u = 0; g->tex(0, cell); g->tex(1, diff[0]); g->tex(2, diff[1]); g->tex(3, far[0]); g->tex(4, far[1]);
			for (int l = 0; l < 4; l++) {
				if (l) for (int k = 0; k < C / 4; k++) g->tex(k, a[!(l & 1)][k]);
				GLuint *to = l < 3 ? a[l & 1] : c; use(l == 0 ? pFirst : l < 3 ? pMid : pLast); for (int k = 0; k < (l < 3 ? 2 : 3); k++) { g->target({to[k * 4], to[k * 4 + 1], to[k * 4 + 2], to[k * 4 + 3]}, w, q); g->BindBufferBase(GL_UNIFORM_BUFFER, 0, ub[u++]); g->go(); }
			}
			for (int k = 0; k < K / 4; k++) g->tex(k, c[k]);
			g->tex(K / 4, cell); use(pDraw); for (auto &t : row) { g->target({t}, w, q); g->BindBufferBase(GL_UNIFORM_BUFFER, 0, ub[u++]); g->go(); }
			for (int k = 0; k < 3; k++) { g->tex(k, row[k]); g->tex(3 + k, c[K / 4 + k]); }
			g->tex(6, far[0]); g->tex(7, old);
		}
		g->target({tint[0]}, w, q); use(pSoft); g->go(); g->tex(10, tint[0]); g->target({tint[1]}, w, q); use(pTint); g->go(); g->tex(10, tint[1]);
		g->target(net ? std::vector<GLuint>{rgb[id % RING], hist[!turn]} : std::vector<GLuint>{rgb[id % RING]}, W * 3 / 2, h * 3 / 2); use(net ? pShow : pPlain); g->go(); made[id % RING] = last = id; turn = !turn;
	}
	bool has(uint64_t id, int h) const { return ok && made[id % RING] == id && H == h; }
	float speed() { std::vector<double> t; for (int k = 0; k < 24; k++) { double s = now(); run(k + 1, 480, k & 1, 30, true); g->Finish(); s = now() - s; if (k > 8 || (k == 2 && s > .03)) t.push_back(s); if (k == 2 && s > .03) break; } std::sort(t.begin(), t.end()); last = 0; for (auto &v : made) v = 0; return ms = t[t.size() / 2] * 1e3; }
};
