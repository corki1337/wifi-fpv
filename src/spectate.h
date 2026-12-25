// SPDX-License-Identifier: MIT
// Whole pictures (the Spectate preset and any choice that needs them). A thread turns fields into full pictures (still parts keep both
// fields, moving parts one), sharpens them and finds the motion between them. The graphics card then draws the moment the monitor
// is about to show, between two pictures, enlarged and with stronger colour.
#include "ainet.h"
#include "aisharp.h"

// Block matching, coarse to fine, for the moment half way between two pictures. The blocks that can be trusted also give one motion of the camera for the
// whole picture (shift, turn, zoom, tilt); a block keeps its own vector only if it fits clearly better. So noise and dropouts don't lead it astray.
struct Motion {
	struct Img { int w = 0, h = 0; std::vector<uint8_t> p; };
	struct V { int x, y; };
	static constexpr int GW = 80; int gh = 60; std::vector<float> v, prev;   // v: one vector per 8x8 pixels, in pixels per field; prev: the last ones, first guess for the next. Clear it when a field is missing
	float miss = 0, rough = 0, fit = 0, noise = 0;     // mean difference left (0-255), the same at a quarter of the size, share of trusted blocks that move with the camera, what noise alone leaves
	static Img down(const Img &a) {
		Img o; o.w = a.w / 2; o.h = a.h / 2; o.p.resize(o.w * o.h);
		for (int y = 0; y < o.h; y++) { const uint8_t *s = &a.p[2 * y * a.w], *t = s + a.w; uint8_t *d = &o.p[y * o.w]; for (int x = 0; x < o.w; x++) d[x] = (s[2 * x] + s[2 * x + 1] + t[2 * x] + t[2 * x + 1] + 2) >> 2; }
		return o;
	}
	static std::array<Img, 4> pyramid(const Img &full) { std::array<Img, 4> r; r[3] = full; r[0] = down(full); r[1] = down(r[0]); r[2] = down(r[1]); return r; }
	// 8x8 block around (cx, cy), half of the motion taken from each picture. Far outside: no match
	static int sad(const Img &a, const Img &b, int cx, int cy, int vx, int vy) {
		int ax = cx - 4 - (vx >> 1), ay = cy - 4 - (vy >> 1), bx = ax + vx, by = ay + vy;
		if (ax < 0 || ay < 0 || bx < 0 || by < 0 || ax + 8 > a.w || bx + 8 > a.w || ay + 8 > a.h || by + 8 > a.h) return 1 << 20;
		int s = 0; for (int j = 0; j < 8; j++) { const uint8_t *p = &a.p[(ay + j) * a.w + ax], *q = &b.p[(by + j) * a.w + bx]; for (int i = 0; i < 8; i++) s += std::abs(p[i] - q[i]); }
		return s;
	}
	typedef std::array<double, 8> P;
	static void at(const P &p, float x, float y, float &u, float &w) { u = p[0] + p[1] * x + p[2] * y + (p[6] * x + p[7] * y) * x; w = p[3] + p[4] * x + p[5] * y + (p[6] * x + p[7] * y) * y; }
	static bool solve(double (&A)[8][9], P &p) {
		for (int i = 0; i < 8; i++) {
			int m = i; for (int j = i + 1; j < 8; j++) if (std::fabs(A[j][i]) > std::fabs(A[m][i])) m = j;
			if (std::fabs(A[m][i]) < 1e-9) return false;
			if (m != i) for (int k = 0; k < 9; k++) std::swap(A[i][k], A[m][k]);
			for (int j = 0; j < 8; j++) if (j != i) { double f = A[j][i] / A[i][i]; for (int k = i; k < 9; k++) A[j][k] -= f * A[i][k]; }
		}
		for (int i = 0; i < 8; i++) p[i] = A[i][8] / A[i][i];
		return true;
	}
	// u: vectors of a grid w x h, c: how much each can be trusted. Returns the share (by trust) that moves with the camera
	static float camera(const std::vector<float> &u, const std::vector<float> &c, int w, int h, float unit, P &p) {
		std::vector<float> X, Y; double all = 0; for (int k = 0; k < w * h; k++) if (c[k] > 0) { if (c[k] > .3f) { X.push_back(u[2 * k]); Y.push_back(u[2 * k + 1]); } all += c[k]; }
		if (X.size() < 30) return 0;
		auto med = [](std::vector<float> &q) { std::nth_element(q.begin(), q.begin() + q.size() / 2, q.end()); return q[q.size() / 2]; };
		p = {}; p[0] = med(X); p[3] = med(Y); float in = 0;
		for (int it = 0; it < 6; it++) {
			const float r2 = std::pow(unit * std::max(1.f, 4.f - it), 2.f); double A[8][9] = {}; double good = 0;
			for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { int k = y * w + x; if (c[k] <= 0) continue;
				float fx = (x + .5f) * 2 / w - 1, fy = (y + .5f) * 2 / h - 1, a, b; at(p, fx, fy, a, b); float du = u[2 * k] - a, dv = u[2 * k + 1] - b, e = (du * du + dv * dv) / r2, q = c[k] / ((1 + e) * (1 + e)); if (e < 2) good += c[k];
				const double U[8] = {1, fx, fy, 0, 0, 0, fx * fx, fx * fy}, Vv[8] = {0, 0, 0, 1, fx, fy, fx * fy, fy * fy};
				for (int i = 0; i < 8; i++) { for (int j = i; j < 8; j++) A[i][j] += q * (U[i] * U[j] + Vv[i] * Vv[j]); A[i][8] += q * (U[i] * u[2 * k] + Vv[i] * u[2 * k + 1]); } }
			for (int i = 0; i < 8; i++) { for (int j = 0; j < i; j++) A[i][j] = A[j][i]; A[i][i] += 1e-3 * all * (i == 0 || i == 3 ? 1e-4 : i > 5 ? 1 : .1); }
			in = good / all; P n = p; if (!solve(A, n)) return 0; p = n;
		}
		return in;
	}
	void find(const std::array<Img, 4> &a, const std::array<Img, 4> &b) {
		std::vector<V> last; int lw = 0, lh = 0; std::vector<int> cost; std::vector<float> fv, conf; P cam{}; float usual = 0; fit = 0; const bool old = prev.size() == size_t(a[0].w / 4) * (a[0].h / 4) * 2; const int pw = a[0].w / 4;
		for (int l = 2; l >= 0; l--) {
			const Img &A = a[l], &B = b[l]; int gw = A.w / 4, h = A.h / 4; std::vector<V> g(gw * h); cost.assign(gw * h, 0); const float sc = 1.f / (2 << l); const float have = fit;
			for (int y = 0; y < h; y++) for (int x = 0; x < gw; x++) {
				int cx = std::clamp(4 * x + 2, 4, A.w - 4), cy = std::clamp(4 * y + 2, 4, A.h - 4); V best{0, 0}, pred{0, 0}; int bc = sad(A, B, cx, cy, 0, 0) - 24;
				auto tryv = [&](V c, int extra) { int s = sad(A, B, cx, cy, c.x, c.y); if (s >= 1 << 20) return; s += extra; if (s < bc) { bc = s; best = c; } };
				if (old) { int k = std::min(y << l, (a[0].h / 4) - 1) * pw + std::min(x << l, pw - 1); tryv({(int)std::lround(prev[2 * k] * sc), (int)std::lround(prev[2 * k + 1] * sc)}, 0); }
				if (have > .3f) { float u, w; at(cam, (x + .5f) * 2 / gw - 1, (y + .5f) * 2 / h - 1, u, w); tryv({(int)std::lround(u * sc), (int)std::lround(w * sc)}, 0); }
				if (l == 2) {
					if (x) pred = g[y * gw + x - 1]; else if (y) pred = g[(y - 1) * gw];
					for (int j = -6; j <= 6; j++) for (int i = -9; i <= 9; i++) tryv({i, j}, 4 * (std::abs(i - pred.x) + std::abs(j - pred.y)));
				} else {
					for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) { V c = last[std::clamp(y / 2 + j, 0, lh - 1) * lw + std::clamp(x / 2 + i, 0, lw - 1)]; tryv({2 * c.x, 2 * c.y}, i || j ? 12 : 0); }
					if (x) tryv(g[y * gw + x - 1], 8);
					if (y) tryv(g[(y - 1) * gw + x], 8);
					V m = best; for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) if (i || j) tryv({m.x + i, m.y + j}, 6);
				}
				g[y * gw + x] = best; cost[y * gw + x] = std::max(0, bc);
			}
			std::vector<int> cs = cost; std::nth_element(cs.begin(), cs.begin() + cs.size() / 2, cs.end()); const float mid = cs[cs.size() / 2] + 30;   // what a block that fits is left with; still: the quietest tenth, noise alone
			std::nth_element(cs.begin(), cs.begin() + cs.size() / 10, cs.end()); const float still = cs[cs.size() / 10] + 16; usual = mid;
			if (l < 2) {                                         // the camera's motion, from blocks that fit as well as most do and have something to hold on to
				fv.assign(2 * gw * h, 0); conf.assign(gw * h, 0);
				for (int y = 0; y < h; y++) for (int x = l ? 0 : y & 1; x < gw; x += l ? 1 : 2) { int k = y * gw + x; V c = g[k]; fv[2 * k] = c.x / sc; fv[2 * k + 1] = c.y / sc; int cx = std::clamp(4 * x + 2, 4, A.w - 4), cy = std::clamp(4 * y + 2, 4, A.h - 4), s = sad(A, B, cx, cy, c.x, c.y);
					if (s >= 1 << 20) continue;
					int e = std::min({std::max(sad(A, B, cx, cy, c.x - 2, c.y), 0), sad(A, B, cx, cy, c.x + 2, c.y), sad(A, B, cx, cy, c.x, c.y - 2), sad(A, B, cx, cy, c.x, c.y + 2)}) - s;
					float q = std::clamp((e - .1f * mid) / (.5f * mid + 60), 0.f, 1.f); conf[k] = q * std::clamp(2.2f - s / mid, 0.f, 1.f); }
				fit = camera(fv, conf, gw, h, l ? 3.f : 1.5f, cam);
			}
			if (!l) { noise = still / 64;
				v.assign(4 * gw * h, 0.f); std::vector<char> own(gw * h, 1); const bool cm = fit > .3f;
				for (int y = 0; y < h; y++) for (int x = 0; x < gw; x++) if (cm) {
					int k = y * gw + x, cx = std::clamp(4 * x + 2, 4, A.w - 4), cy = std::clamp(4 * y + 2, 4, A.h - 4); float u, w; at(cam, (x + .5f) * 2 / gw - 1, (y + .5f) * 2 / h - 1, u, w); V c{(int)std::lround(u * sc), (int)std::lround(w * sc)};
					int s = sad(A, B, cx, cy, g[k].x, g[k].y), sm = sad(A, B, cx, cy, c.x, c.y); if (sm >= 1 << 20) sm = s + mid;
					const float bad = std::clamp(s / mid - 2.2f, 0.f, 1.f);   // bad: a block that nothing fits
					if (sm < s + .1f * still + .25f * bad * s) { own[k] = 0; g[k] = c; v[4 * k] = u; v[4 * k + 1] = w; }
				}
				last.assign(g.begin(), g.end()); lw = gw; lh = h; cost.assign(own.begin(), own.end());
			}
			std::vector<V> f(g.size());
			for (int y = 0; y < h; y++) for (int x = 0; x < gw; x++) { int X[9], Y[9], n = 0; for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) { V c = g[std::clamp(y + j, 0, h - 1) * gw + std::clamp(x + i, 0, gw - 1)]; X[n] = c.x; Y[n++] = c.y; } std::nth_element(X, X + 4, X + 9); std::nth_element(Y, Y + 4, Y + 9); f[y * gw + x] = {X[4], Y[4]}; }
			last = f; lw = gw; lh = h;
		}
		const Img &A = a[3], &B = b[3], &Q = a[1], &R = b[1]; gh = lh; double sum = 0, sq = 0; int nq = 0; const bool fine = noise < 20;
		const float alone = std::clamp((10 - noise) / 3, 0.f, 1.f), fits = 2.2f * usual;      // on a good signal a block that fits is believed by itself: near things move their own way
		auto close = [&](int k, V c, float &u, float &w) -> int {       // the best match within a pixel of c, then the bottom of a parabola through three costs
			const int cx = 8 * (k % GW) + 4, cy = 8 * (k / GW) + 4; V m = c; int s = sad(A, B, cx, cy, c.x, c.y), bc = s - 12; for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) if (int e = sad(A, B, cx, cy, m.x + i, m.y + j); e < bc) { bc = s = e; c = {m.x + i, m.y + j}; }
			auto sub = [&](int dx, int dy) { int l = sad(A, B, cx, cy, c.x - dx, c.y - dy), r = sad(A, B, cx, cy, c.x + dx, c.y + dy), q = std::max(l, r); if (q >= 1 << 20 || q - s < 40) return 0.f; return .5f * (l - r) / (q - std::min({s, l, r})); };
			u = c.x + sub(1, 0); w = c.y + sub(0, 1); return s;
		};
		if (fit > .3f) {                                         // the camera's motion again, now to a fraction of a pixel: from every other trusted block at full size
			fv.assign(2 * GW * gh, 0); for (int k = 0; k < GW * gh; k++) if (conf[k] > 0) close(k, {2 * last[k].x, 2 * last[k].y}, fv[2 * k], fv[2 * k + 1]);
			P p = cam; if (camera(fv, conf, GW, gh, .5f, p) > .1f) for (int k = 0; k < GW * gh; k++) if (!cost[k]) at(p, (k % GW + .5f) * 2 / GW - 1, (k / GW + .5f) * 2 / gh - 1, v[4 * k], v[4 * k + 1]);
		}
		for (int y = 0; y < gh; y++) for (int x = 0; x < GW; x++) {
			const int k = y * GW + x, cx = 8 * x + 4, cy = 8 * y + 4;
			if (!cost[k] && alone > 0) { float a, b; if (close(k, {(int)std::lround(v[4 * k]), (int)std::lround(v[4 * k + 1])}, a, b) < fits) { a -= v[4 * k]; b -= v[4 * k + 1]; const float q = alone * std::clamp((std::hypot(a, b) - .4f) / .3f, 0.f, 1.f); v[4 * k] += q * a; v[4 * k + 1] += q * b; } }
			if (cost[k]) { v[4 * k] = 2 * last[k].x; v[4 * k + 1] = 2 * last[k].y; if (fine) close(k, {2 * last[k].x, 2 * last[k].y}, v[4 * k], v[4 * k + 1]); }
			sum += std::min(sad(A, B, cx, cy, std::lround(v[4 * k]), std::lround(v[4 * k + 1])), 64 * 60);
			if (x % 2 == 0 && y % 2 == 0) { int e = sad(Q, R, std::clamp(2 * x + 2, 4, Q.w - 4), std::clamp(2 * y + 2, 4, Q.h - 4), std::lround(v[4 * k] / 4), std::lround(v[4 * k + 1] / 4)); if (e < 1 << 20) { sq += std::min(e, 64 * 60); nq++; } }
		}
		miss = sum / (GW * gh) / 64; rough = nq ? sq / nq / 64 : 99;
		prev.resize(2 * GW * gh); for (int k = 0; k < GW * gh; k++) { prev[2 * k] = v[4 * k]; prev[2 * k + 1] = v[4 * k + 1]; }
	}
};

struct Spectate {
	struct Pic { std::vector<uint32_t> px; std::array<Motion::Img, 4> pyr; int h = 480; uint64_t id = 0; double t = 0, born = 0, period = 1001 / 60000.; float lo = 0, hi = 255; std::vector<uint32_t> raw, plain; std::vector<float> v; bool shift = false, follows = false; float snr = 0; };   // raw, v...: for the network
	struct Pair { std::shared_ptr<Pic> a, b; std::vector<float> v; int gh = 60; bool good = false; };
	struct Field { std::vector<uint32_t> px; std::vector<uint8_t> y; int h = 0; bool shift = false; uint64_t n = 0; };
	Motion mo; std::mutex m; std::deque<std::shared_ptr<Pair>> q; double lag = .004; std::atomic<double> ms{0}, find_ms{1.5}; std::condition_variable ready; std::atomic<bool> news{false};   // lag: from the end of a field until its picture is ready; ms: the work on it, find_ms: its search for motion
	std::atomic<bool> stop{false}; std::thread th; Field f[4]; std::shared_ptr<Pic> last; float lo = 0, hi = 255; uint64_t id = 0; double clock = 0, err0 = 0; float lates[64] = {};
	std::deque<std::shared_ptr<Pic>> todo; AiNet nets[2]; AiSharp sharp; int which = -1; std::atomic<int> behind{0}; bool used = false, tried = false;   // pictures the network has yet to clean; nets: lite, full

	static int luma(uint32_t c) { return (77 * (c >> 16 & 255) + 150 * (c >> 8 & 255) + 29 * (c & 255)) >> 8; }
	void build(Pic &o) {                                    // f[0]: newest field, f[1]..f[3]: the ones before
		const Field &c = f[0]; int h = c.h; o.h = h; o.px = c.px; std::vector<uint8_t> Y = c.y; float snr = st.snr;
		bool weave = true; for (int k = 1; k < 4; k++) weave &= f[k].h == h && f[k].n + k == c.n && f[k].shift == (c.shift ^ (k & 1));
		if (weave) for (int y = !c.shift; y < h; y += 2) {    // lines this field didn't bring: from the last field where nothing moves
			int u = std::max(y - 1, int(c.shift)), d = y + 1 < h ? y + 1 : y - 1; int e[W + 8] = {}; const float lim = 10 + std::max(0.f, 30 - snr);
			for (int x = 0; x < W; x++) e[x + 4] = std::max({std::abs(c.y[u * W + x] - f[2].y[u * W + x]), std::abs(c.y[d * W + x] - f[2].y[d * W + x]), std::abs(f[1].y[y * W + x] - f[3].y[y * W + x])});
			for (int x = 0; x < W; x++) {                         // sticks out from the lines above and below: more likely motion than detail
				int A = c.y[u * W + x], B = c.y[d * W + x], z = f[1].y[y * W + x], o = std::max(std::min(A, B) - z, z - std::max(A, B)); e[x + 4] = std::max(e[x + 4], 2 * (o - 10)); }
			for (int x = 0; x < W; x++) {
				float s = (e[x + 2] + e[x + 3] + e[x + 4] + e[x + 5] + e[x + 6]) / 5.f; int k = 256 * std::clamp((s - lim * .6f) / lim, 0.f, 1.f); uint32_t n = c.px[y * W + x], p = f[1].px[y * W + x];
				uint32_t rb = (((n & 0xff00ff) * k + (p & 0xff00ff) * (256 - k)) >> 8) & 0xff00ff, g = (((n & 0xff00) * k + (p & 0xff00) * (256 - k)) >> 8) & 0xff00; o.px[y * W + x] = 0xff000000u | rb | g; Y[y * W + x] = luma(rb | g);
			}
		}
		int hist[256] = {}; for (int y = 8; y < h - 8; y += 4) for (int x = 16; x < W - 16; x += 4) hist[Y[y * W + x]]++;
		int tot = ((h - 13) / 4) * ((W - 29) / 4), s = 0, a = 0, b = 255; for (; a < 255 && (s += hist[a]) < tot / 100; a++) {} for (s = 0; b > 0 && (s += hist[b]) < tot / 100; b--) {}
		lo += .04f * (std::min(a, 60) - lo); hi += .04f * (std::max(b, 150) - hi); o.lo = lo; o.hi = hi;   // slowly, so brightness doesn't pump
		Motion::Img full; full.w = W; full.h = h; full.p = Y; o.pyr = Motion::pyramid(full);
		float k = .9f * std::clamp((snr - 14) / 14, 0.f, 1.f), core = 2 + std::clamp((34 - snr) / 4, 0.f, 6.f); if (k < .05f || !sharpen) return;
		for (int y = 1; y < h - 1; y++) for (int x = 2; x < W - 2; x++) {   // sharpen: small differences are noise, big ones are sharp already
			const uint8_t *p = &Y[y * W + x]; int bl = 2 * (p[-2] + p[-1] + 2 * p[0] + p[1] + p[2]) + p[-W - 1] + 2 * p[-W] + p[-W + 1] + p[W - 1] + 2 * p[W] + p[W + 1]; float d = p[0] - bl / 20.f, e = std::fabs(d) - core; if (e <= 0) continue;
			int add = std::copysign(k * std::min(e, 22.f), d); uint32_t &z = o.px[y * W + x]; int R = std::clamp(int(z >> 16 & 255) + add, 0, 255), G = std::clamp(int(z >> 8 & 255) + add, 0, 255), B = std::clamp(int(z & 255) + add, 0, 255); z = 0xff000000u | R << 16 | G << 8 | B;
		}
	}
	void step(double born) {                               // one more field is in f[0]
		double t0 = now(); auto o = std::make_shared<Pic>(); build(*o); o->id = ++id; o->period = o->h == 576 ? .02 : 1001 / 60000.;
		// fields come evenly, their arrival here doesn't: follow it slowly
		uint64_t gap = f[1].n ? std::min<uint64_t>(f[0].n - f[1].n, 100) : 100; double want = clock + gap * o->period, err = born - want; bool slip = std::fabs(err) > .03 || (std::fabs(err) > .008 && std::fabs(err - err0) < .004);   // twice the same: the signal itself moved
		err0 = err; clock = slip ? born : want + .03 * err; o->t = clock; o->born = born;
		auto p = std::make_shared<Pair>(); p->a = last ? last : o; p->b = o; last = o;
		if ((smoothmotion || ai_on) && p->a != o && p->a->h == o->h && gap == 1) { double t1 = now(); mo.find(p->a->pyr, o->pyr); find_ms = find_ms + .02 * ((now() - t1) * 1e3 - find_ms); p->v = mo.v; p->gh = mo.gh; p->good = mo.miss < 20; o->follows = true; if (mo.rough < 24) o->v = mo.v; } else mo.prev.clear();
		if (split) o->plain = f[0].px;
		if (ai_on) { o->shift = f[0].shift; o->snr = st.snr; o->raw.resize(W * o->h / 2); for (int y = 0; y < o->h / 2; y++) std::copy_n(&f[0].px[(2 * y + o->shift) * W], W, &o->raw[y * W]); }
		double e = now(); ms = ms + .02 * ((e - t0) * 1e3 - ms); std::lock_guard<std::mutex> l(m); lates[id % 64] = std::clamp(e - o->t, 0., .03); float l1 = 0, l2 = 0; for (float x : lates) if (x > l1) { l2 = l1; l1 = x; } else l2 = std::max(l2, x);
		lag = std::max<double>(l2, lag - .0002);           // enough for all fields of the last second but the latest one
		 q.push_back(p); while (q.size() > 4) q.pop_front();
		news = true; ready.notify_all();
		if (ai_on) todo.push_back(o); else todo.clear();
		if (todo.size() > 4) { todo.erase(todo.begin(), todo.end() - 1); todo.back()->follows = false; behind += 40; } else if (behind > 0) behind--;   // the window fell behind: start afresh
	}
	void start() { th = std::thread([this] {
		uint64_t seen = 0;
		while (!stop) {
			for (int k = 3; k; k--) std::swap(f[k], f[k - 1]);   // oldest buffers get reused
			double born; bool got = false;
			while (!stop && !got) { std::unique_lock<std::mutex> l(scr.m); got = scr.c.wait_for(l, std::chrono::milliseconds(100), [&] { return scr.held && scr.draw != seen; }); if (got) { seen = scr.draw; f[0].n = scr.fields; f[0].h = scr.h; f[0].shift = scr.shift; born = scr.t; f[0].px.assign(scr.whole.begin(), scr.whole.begin() + W * scr.h); } }
			if (!got) break;
			f[0].y.resize(f[0].px.size()); for (size_t k = 0; k < f[0].px.size(); k++) f[0].y[k] = luma(f[0].px[k]);
			step(born);
		} }); }
	~Spectate() { stop = true; if (th.joinable()) th.join(); }

	// ---- drawing, on the window's thread
#define GLF(X) X(CREATESHADER, CreateShader) X(SHADERSOURCE, ShaderSource) X(COMPILESHADER, CompileShader) X(GETSHADERIV, GetShaderiv) X(GETSHADERINFOLOG, GetShaderInfoLog) X(CREATEPROGRAM, CreateProgram) X(ATTACHSHADER, AttachShader) \
	X(LINKPROGRAM, LinkProgram) X(GETPROGRAMIV, GetProgramiv) X(USEPROGRAM, UseProgram) X(GETUNIFORMLOCATION, GetUniformLocation) X(UNIFORM1I, Uniform1i) X(UNIFORM1F, Uniform1f) X(UNIFORM2F, Uniform2f) X(ACTIVETEXTURE, ActiveTexture)
#define GL1(X) X(void, GenTextures, (GLsizei, GLuint *)) X(void, BindTexture, (GLenum, GLuint)) X(void, TexParameteri, (GLenum, GLenum, GLint)) X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) X(void, PushAttrib, (GLbitfield)) X(void, PopAttrib, ()) \
	X(void, Begin, (GLenum)) X(void, End, ()) X(void, Vertex2f, (GLfloat, GLfloat)) X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) X(void, Disable, (GLenum)) X(void, GetIntegerv, (GLenum, GLint *)) X(void, PixelStorei, (GLenum, GLint)) X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)) X(GLenum, GetError, ())
#define X(U, N) PFNGL##U##PROC N = nullptr;
	GLF(X)
#undef X
#define X(R, N, A) R (APIENTRY *N) A = nullptr;
	GL1(X)
#undef X
	bool ok = false; GLuint prog = 0, tex[4] = {}; uint64_t have[2] = {}; std::shared_ptr<Pair> cur, moved; double top_t = 0; uint64_t top = 0;   // top: the picture that shows (most), and when its last line came
	static constexpr const char *VS = "#version 120\nvarying vec2 uv; void main() { uv = vec2(gl_Vertex.x, 1. - gl_Vertex.y) * .5 + vec2(.5, 0.); gl_Position = vec4(gl_Vertex.xy, 0., 1.); }";
	static constexpr const char *FS_ = R"(#version 120
varying vec2 uv; uniform sampler2D A, B, M; uniform float a, motion, vivid, lo, hi; uniform vec2 size, field, tune;      // tune: sharpness more or less than designed, gamma
vec3 cubic(sampler2D t, vec2 p) {                      // Catmull-Rom in 9 reads: sharper than the usual enlarging
	vec2 s = p * size, c = floor(s - .5) + .5, f = s - c, w0 = f * (-.5 + f * (1. - .5 * f)), w1 = 1. + f * f * (-2.5 + 1.5 * f), w2 = f * (.5 + f * (2. - 1.5 * f)), w3 = f * f * (-.5 + .5 * f), w = w1 + w2;
	vec2 p0 = (c - 1.) / size, p1 = (c + w2 / w) / size, p3 = (c + 2.) / size;
	vec3 r = texture2D(t, p0).rgb * w0.x * w0.y + texture2D(t, vec2(p1.x, p0.y)).rgb * w.x * w0.y + texture2D(t, vec2(p3.x, p0.y)).rgb * w3.x * w0.y
		+ texture2D(t, vec2(p0.x, p1.y)).rgb * w0.x * w.y + texture2D(t, p1).rgb * w.x * w.y + texture2D(t, vec2(p3.x, p1.y)).rgb * w3.x * w.y
		+ texture2D(t, vec2(p0.x, p3.y)).rgb * w0.x * w3.y + texture2D(t, vec2(p1.x, p3.y)).rgb * w.x * w3.y + texture2D(t, p3).rgb * w3.x * w3.y;
	return clamp(r, 0., 1.);
}
float inside(vec2 p) { vec2 d = step(vec2(0.), p) * step(p, vec2(1.)); return d.x * d.y; }
void main() {
	vec3 c; vec2 q = uv;
	if (motion < .5) c = cubic(B, uv);
	else {
		vec2 v = texture2D(M, uv).xy / field, pa = uv - a * v, pb = uv + (1. - a) * v; vec3 x = cubic(A, pa), y = cubic(B, pb);
		float w = mix(a, smoothstep(.35, .65, a), smoothstep(.06, .2, length(x - y)));   // where they disagree, the nearer one: no ghosts
		float ia = inside(pa), ib = inside(pb); if (ia != ib) w = ib; c = mix(x, y, w); q = pb;
	}
	if (tune.x != 0.) {                                 // the detail once more, or less of it
		vec2 e = 1.2 / size; vec3 d = texture2D(B, q).rgb - (texture2D(B, q + e).rgb + texture2D(B, q - e).rgb + texture2D(B, q + vec2(e.x, -e.y)).rgb + texture2D(B, q + vec2(-e.x, e.y)).rgb) / 4.;
		c = clamp(c + clamp(dot(d, vec3(.299, .587, .114)) * tune.x, -.2, .2), 0., 1.);
	}
	if (vivid > 0.) {
		float l = dot(c, vec3(.299, .587, .114)), m = clamp((l - .6 * lo) * clamp(.96 / max(hi - .6 * lo, .1), 1., 1.3), 0., 1.); m = mix(m, m * m * (3. - 2. * m), .1);
		vec3 k = c * min(m / max(l, .02), 1.4); float l2 = dot(k, vec3(.299, .587, .114));   // scaling keeps the colours' balance
		float s = max(k.r, max(k.g, k.b)) - min(k.r, min(k.g, k.b)); vec3 d = (k - l2) * (1. + (.55 - .35 * clamp(s * 1.6, 0., 1.)) * clamp((s - .015) / .05, 0., 1.));   // pale colours gain most, grey stays grey
		float w = max(max(d.r, max(d.g, d.b)) / max(1. - l2, .001), -min(d.r, min(d.g, d.b)) / max(l2, .001)); if (w > .92) d *= (1. - .08 * exp((.92 - w) / .08)) / w;   // full colours don't run into the wall
		c = mix(c, clamp(l2 + d, 0., 1.), vivid);
	}
	gl_FragColor = vec4(pow(clamp(c, 0., 1.), vec3(tune.y)), 1.);
})";
	bool init(SDL_Renderer *r) {
		SDL_RendererInfo i; if (SDL_GetRendererInfo(r, &i) || strcmp(i.name, "opengl")) return false;
#define X(U, N) N = (PFNGL##U##PROC)SDL_GL_GetProcAddress("gl" #N); if (!N) return false;
		GLF(X)
#undef X
#define X(R, N, A) N = (R (APIENTRY *) A)SDL_GL_GetProcAddress("gl" #N); if (!N) return false;
		GL1(X)
#undef X
		auto sh = [&](GLenum k, const char *s) { GLuint x = CreateShader(k); ShaderSource(x, 1, &s, nullptr); CompileShader(x); GLint g = 0; GetShaderiv(x, GL_COMPILE_STATUS, &g); if (!g) { char b[800] = ""; GetShaderInfoLog(x, sizeof b, nullptr, b); fprintf(stderr, "spectate: %s\n", b); } return x; };
		prog = CreateProgram(); AttachShader(prog, sh(GL_VERTEX_SHADER, VS)); AttachShader(prog, sh(GL_FRAGMENT_SHADER, FS_)); LinkProgram(prog); GLint g = 0; GetProgramiv(prog, GL_LINK_STATUS, &g); if (!g) return false;
		SDL_RenderFlush(r); PushAttrib(GL_ALL_ATTRIB_BITS); GenTextures(4, tex);
		for (int k = 0; k < 4; k++) { BindTexture(GL_TEXTURE_2D, tex[k]); TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR); TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE); }
		PopAttrib(); return ok = true;
	}
	// the bigger network if this graphics card has time for it, the small one if not, none if that is too slow as well
	void ai(const std::string &dir, const std::string &want) {
		if (!ok || want == "off" || tried) return;
		tried = true; const char *gl = (const char *)((const GLubyte *(APIENTRY *)(GLenum))SDL_GL_GetProcAddress("glGetString"))(GL_RENDERER); if (want == "auto" && gl && (strstr(gl, "llvmpipe") || strstr(gl, "softpipe"))) return;   // no graphics card
		const char *N[2] = {"lite", "full"}; const float limit[2] = {7, 4}; for (int k = 1; k >= 0 && which < 0; k--) if (want == "auto" || want == N[k]) { if (!nets[k].load(dir + "/ai/" + N[k] + ".bin")) continue; if (nets[k].speed() < limit[k] || want == N[k]) which = k; printf("AI %s: %.1f ms per field%s\n", N[k], nets[k].ms, which == k ? "" : ", too slow here"); }
		if (which >= 0 && sharp.load(nets[which], dir + "/ai/sharp.bin")) {   // the drawing network if there is time left, an ordinary filter if not
			const float left = 9 - nets[which].ms; bool had = sharp.net; if (had && sharp.speed() > left) sharp.net = false; if (!sharp.net && sharp.speed() > left) sharp.ok = false;
			printf("Sharp edges: %s%.1f ms per picture\n", !sharp.ok ? "off, too slow here, " : sharp.net ? "AI, " : had ? "filter (AI is too slow here), " : "filter, ", sharp.ms); }
		fflush(stdout);
	}
	void lost() { have[0] = have[1] = 0; moved = nullptr; prog = 0; ok = false; ai_on = false; which = -1; tried = false; for (auto &n : nets) { n.ok = false; n.H = 0; n.done = 0; } sharp.ok = false; sharp.H = 0; }    // the graphics card forgot everything
	bool wait(int most) { std::unique_lock<std::mutex> l(m); ready.wait_for(l, std::chrono::milliseconds(most), [&] { return news.load(); }); return news.exchange(false); }   // for the next picture
	static float gamma() { return std::exp2(-brightness * .9f); }
	// Vivid colour and brightness for a picture that is still being drawn line by line
	float lo1 = 0, hi1 = 255; double t1 = 0;
	void plain(SDL_Renderer *r, SDL_Rect d, int rh, const uint32_t *px, int h, bool fresh) {
		if (fresh && now() - t1 > .015) { t1 = now(); int hist[256] = {}, n = 0, s = 0, a = 0, b = 255; for (int y = 8; y < h - 8; y += 5) for (int x = 16; x < W - 16; x += 5) { hist[luma(px[y * W + x])]++; n++; }
			for (; a < 255 && (s += hist[a]) < n / 100; a++) {} for (s = 0; b > 0 && (s += hist[b]) < n / 100; b--) {} lo1 += .04f * (std::min(a, 60) - lo1); hi1 += .04f * (std::max(b, 150) - hi1); }
		SDL_RenderFlush(r); GLint old = 0; GetIntegerv(GL_CURRENT_PROGRAM, &old); PushAttrib(GL_ALL_ATTRIB_BITS); PixelStorei(GL_UNPACK_ROW_LENGTH, 0); PixelStorei(GL_UNPACK_ALIGNMENT, 4);
		ActiveTexture(GL_TEXTURE1); BindTexture(GL_TEXTURE_2D, tex[3]); TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, h, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, px); UseProgram(prog); auto u = [&](const char *n) { return GetUniformLocation(prog, n); };
		Uniform1i(u("A"), 0); Uniform1i(u("B"), 1); Uniform1i(u("M"), 2); Uniform1f(u("motion"), 0); Uniform2f(u("size"), W, h); Uniform1f(u("vivid"), vivid ? std::clamp(((float)st.snr - 18) / 12, 0.f, 1.f) * vividness : 0); Uniform2f(u("tune"), 0, gamma()); Uniform1f(u("lo"), lo1 / 255); Uniform1f(u("hi"), hi1 / 255);
		Disable(GL_BLEND); Disable(GL_SCISSOR_TEST); Disable(GL_DEPTH_TEST); Disable(GL_CULL_FACE); Viewport(d.x, rh - d.y - d.h, d.w, d.h); Begin(GL_TRIANGLES); Vertex2f(-1, -1); Vertex2f(3, -1); Vertex2f(-1, 3); End(); UseProgram(old); PopAttrib();
	}
	// for the delay meter: how bright the picture just drawn is, in 30 strips from top to bottom
	void levels(SDL_Rect d, int rh, float *y) {
		std::vector<uint32_t> b(d.w / 2 * 2); PixelStorei(GL_PACK_ROW_LENGTH, 0); PixelStorei(GL_PACK_ALIGNMENT, 4);
		for (int k = 0; k < 30; k++) { ReadPixels(d.x + d.w / 4, rh - d.y - int((k + .5f) * d.h / 30) - 1, d.w / 2, 2, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, b.data()); long s = 0; for (uint32_t c : b) s += luma(c); y[k] = float(s) / b.size(); }
	}
	// draws the picture for this moment into d; false: nothing to show yet
	bool draw(SDL_Renderer *r, SDL_Rect d, int rh, float hz) {
		bool between = false; float a = 1; double t = now();
		{
			std::lock_guard<std::mutex> l(m); if (!q.empty() && cur && q.back()->b->t < cur->b->t) cur = nullptr;
			if (!q.empty()) { double T = q.back()->b->period; between = smoothmotion && hz > 1 / T + 3; double at = t - T - lag;   // a monitor as slow as the video gains nothing
				if (between) while (!q.empty() && (!cur || at >= q.front()->a->t)) { cur = q.front(); q.pop_front(); } else { cur = q.back(); q.clear(); } }
			else between = smoothmotion && cur && hz > 1 / cur->b->period + 3;
			if (!cur) return false;
			if (between) a = std::clamp(1 + (t - cur->b->period - lag - cur->b->t) / cur->b->period, 0., 1.);
		}
		if (between && !cur->good) { a = a < .5f ? 0 : 1; }
		used = false; bool fine = false; if (ai_on && which >= 0) {
			AiNet &n = nets[which]; for (int k = 0; k < 3; k++) { std::shared_ptr<Pic> p; { std::lock_guard<std::mutex> l(m); if (todo.empty()) break; p = todo.front(); todo.pop_front(); } n.run(p->id, p->raw.data(), p->h, p->shift, p->snr, p->v, p->follows); if (sharpen) sharp.run(p->id, p->h, p->shift, p->snr, p->follows); }
			auto has = [&](const Pic &p) { return n.made[p.id % AiNet::RING] == p.id && n.H == p.h; }; used = has(*cur->a) && has(*cur->b); fine = used && sharpen && sharp.has(cur->a->id, cur->a->h) && sharp.has(cur->b->id, cur->b->h); }
		const Pic &A = *cur->a, &B = *cur->b; bool mix = between && cur->good && A.id != B.id && a < .97f; const Pic &S = between && a < .5f ? A : B; top = S.id; top_t = S.born;
		SDL_RenderFlush(r); GLint old = 0; GetIntegerv(GL_CURRENT_PROGRAM, &old); PushAttrib(GL_ALL_ATTRIB_BITS); PixelStorei(GL_UNPACK_ROW_LENGTH, 0); PixelStorei(GL_UNPACK_ALIGNMENT, 4);
		auto up = [&](const Pic &p) { if (used) return; int k = p.id & 1; if (have[k] == p.id) return; BindTexture(GL_TEXTURE_2D, tex[k]); TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, p.h, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, p.px.data()); have[k] = p.id; };
		ActiveTexture(GL_TEXTURE0); if (mix) { up(A); up(B); if (moved != cur) { BindTexture(GL_TEXTURE_2D, tex[2]); TexImage2D(GL_TEXTURE_2D, 0, 0x881A /* RGBA16F */, Motion::GW, cur->gh, 0, GL_RGBA, GL_FLOAT, cur->v.data()); moved = cur; } } else up(S);
		auto pic = [&](const Pic &p) { return fine ? sharp.rgb[p.id % AiNet::RING] : used ? nets[which].rgb[p.id % AiNet::RING] : tex[p.id & 1]; };
		ActiveTexture(GL_TEXTURE0); BindTexture(GL_TEXTURE_2D, pic(A)); ActiveTexture(GL_TEXTURE1); BindTexture(GL_TEXTURE_2D, pic(mix ? B : S)); ActiveTexture(GL_TEXTURE2); BindTexture(GL_TEXTURE_2D, tex[2]);
		UseProgram(prog); auto u = [&](const char *n) { return GetUniformLocation(prog, n); }; Uniform1i(u("A"), 0); Uniform1i(u("B"), 1); Uniform1i(u("M"), 2); Uniform1f(u("a"), a); Uniform1f(u("motion"), mix); Uniform2f(u("field"), W, B.h); Uniform2f(u("size"), fine ? W * 1.5f : W, fine ? B.h * 1.5f : B.h);
		Uniform1f(u("vivid"), vivid ? std::clamp(((float)st.snr - 18) / 12, used ? .7f : 0.f, 1.f) * vividness : 0); Uniform2f(u("tune"), sharpen ? (sharpness - 1) * 1.2f : 0, gamma()); Uniform1f(u("lo"), S.lo / 255); Uniform1f(u("hi"), S.hi / 255);
		Disable(GL_BLEND); Disable(GL_SCISSOR_TEST); Disable(GL_DEPTH_TEST); Disable(GL_CULL_FACE); Viewport(d.x, rh - d.y - d.h, d.w, d.h); Begin(GL_TRIANGLES); Vertex2f(-1, -1); Vertex2f(3, -1); Vertex2f(-1, 3); End();
		if (split && !S.plain.empty()) {                       // left half: the picture as it came
			ActiveTexture(GL_TEXTURE1); BindTexture(GL_TEXTURE_2D, tex[3]); TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, S.h, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, S.plain.data()); Uniform1f(u("motion"), 0); Uniform1f(u("vivid"), 0); Uniform2f(u("tune"), 0, 1); Uniform2f(u("size"), W, S.h);
			Begin(GL_TRIANGLES); for (float X : {0.f, 1.f}) { float a0 = X ? -.002f : -1, a1 = -.002f; Vertex2f(-1, X ? 1 : -1); Vertex2f(a1, X ? -1 : -1); Vertex2f(X ? a1 : a0, 1); } End(); }
		UseProgram(old); PopAttrib(); return true;
	}
};
static int motiontest() {                              // a textured picture that moves by known amounts
	auto tex = [](double x, double y) { return 128 + 40 * std::sin(x * .11 + 2 * std::sin(y * .05)) + 40 * std::sin(y * .13 + x * .031) + 20 * std::sin(x * .37 + y * .29); }; bool good = true;
	for (auto [vx, vy] : {std::pair<double, double>{0, 0}, {5, 0}, {21, -6}, {-46, 17}}) {
		Motion::Img a, b; a.w = b.w = W; a.h = b.h = 480; a.p.resize(W * 480); b.p.resize(W * 480);
		for (int y = 0; y < 480; y++) for (int x = 0; x < W; x++) { a.p[y * W + x] = tex(x, y) + rand() % 9 - 4; b.p[y * W + x] = tex(x - vx, y - vy) + rand() % 9 - 4; }
		Motion m; double t = now(); auto A = Motion::pyramid(a), B = Motion::pyramid(b); m.find(A, B); t = (now() - t) * 1e3; double e = 0; int n = 0;
		for (int y = 8; y < 52; y++) for (int x = 8; x < 72; x++) { e += std::hypot(m.v[4 * (y * 80 + x)] - vx, m.v[4 * (y * 80 + x) + 1] - vy); n++; }
		e /= n; printf("motion %3.0f,%3.0f: %.2f pixels off, %.1f ms\n", vx, vy, e, t); good &= e < 1;
	}
	return !good;
}
