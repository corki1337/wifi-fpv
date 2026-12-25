// SPDX-License-Identifier: MIT
// The window: a start screen that shows who is on air, then just the picture, with one bar that comes when the mouse moves.
// Everything is drawn into a single overlay that only changes when something on it changes, so it adds no delay to the picture.
#pragma once
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../third_party/stb_truetype.h"
#pragma GCC diagnostic pop
#include <functional>
#include <map>
#include <pwd.h>
#include <sstream>

struct Col { float r, g, b, a = 1; };
static constexpr Col rgb8(unsigned h, float a = 1) { return {float(h >> 16 & 255), float(h >> 8 & 255), float(h & 255), a}; }

struct Rect { float x, y, w, h; bool has(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; } };

struct Canvas {
	int w = 0, h = 0, y0 = 1 << 30, y1 = 0; float s = 1; std::vector<float> px;           // premultiplied; only the rows from y0 to y1 have anything on them
	std::vector<uint8_t> ttf[2]; stbtt_fontinfo font[2];
	struct Glyph { int w, h, x, y; float adv; std::vector<uint8_t> a; }; std::map<std::tuple<int, int, int>, Glyph> cache;

	bool load(const std::string &dir) {
		const char *n[2] = {"Figtree-Medium.ttf", "Figtree-Bold.ttf"};
		for (int k = 0; k < 2; k++) {
			std::ifstream f(dir + "/fonts/" + n[k], std::ios::binary); ttf[k].assign(std::istreambuf_iterator<char>(f), {});
			if (ttf[k].empty() || !stbtt_InitFont(&font[k], ttf[k].data(), 0)) { fprintf(stderr, "missing font %s/fonts/%s\n", dir.c_str(), n[k]); return false; }
		}
		return true;
	}
	void begin(int ww, int hh, float scale) {
		if (ww == w && hh == h) { if (y1 > y0) std::fill(px.begin() + size_t(y0) * w * 4, px.begin() + size_t(y1) * w * 4, 0.f); } else px.assign(size_t(ww) * hh * 4, 0.f);
		w = ww; h = hh; s = scale; y0 = 1 << 30; y1 = 0;
	}
	void put(int x, int y, const Col &c, float cov) {
		if (x < 0 || y < 0 || x >= w || y >= h || cov <= 0) return;
		y0 = std::min(y0, y); y1 = std::max(y1, y + 1);
		float a = c.a * std::min(cov, 1.f), *p = &px[(size_t(y) * w + x) * 4]; p[0] += c.r * a - p[0] * a; p[1] += c.g * a - p[1] * a; p[2] += c.b * a - p[2] * a; p[3] += a - p[3] * a;
	}
	void box(Rect q, Col c, float r = 0, float line = 0) {           // rounded box, filled or outlined
		float x = q.x * s, y = q.y * s, W2 = q.w * s / 2, H2 = q.h * s / 2, cx = x + W2, cy = y + H2; r *= s; line *= s;
		for (int j = std::floor(y); j <= y + 2 * H2; j++) for (int i = std::floor(x); i <= x + 2 * W2; i++) {
			float dx = std::fabs(i + .5f - cx) - W2 + r, dy = std::fabs(j + .5f - cy) - H2 + r;
			float d = std::hypot(std::max(dx, 0.f), std::max(dy, 0.f)) + std::min(std::max(dx, dy), 0.f) - r, cov = std::clamp(.5f - d, 0.f, 1.f);
			if (line) cov = std::min(cov, std::clamp(.5f + d + line, 0.f, 1.f));
			put(i, j, c, cov);
		}
	}
	void line(float x0, float y0, float x1, float y1, float wd, Col c) {     // with round ends
		x0 *= s; y0 *= s; x1 *= s; y1 *= s; float k = wd * s / 2, dx = x1 - x0, dy = y1 - y0, n = std::max(1e-6f, dx * dx + dy * dy);
		for (int j = std::floor(std::min(y0, y1) - k - 1); j <= std::max(y0, y1) + k + 1; j++) for (int i = std::floor(std::min(x0, x1) - k - 1); i <= std::max(x0, x1) + k + 1; i++) {
			float x = i + .5f - x0, y = j + .5f - y0, t = std::clamp((x * dx + y * dy) / n, 0.f, 1.f); put(i, j, c, std::clamp(k + .5f - std::hypot(x - t * dx, y - t * dy), 0.f, 1.f)); }
	}
	void waves(Rect q, float cx, float cy, float step, Col c) {           // rings going out from a point, as from an aerial, inside a box
		cx *= s; cy *= s; step *= s; for (int j = q.y * s; j < (q.y + q.h) * s; j++) for (int i = q.x * s; i < (q.x + q.w) * s; i++) {
			float ex = std::max({q.x * s + 20 * s - i, i - (q.x + q.w - 20) * s, 0.f}), ey = std::max({q.y * s + 20 * s - j, j - (q.y + q.h - 20) * s, 0.f}); if (std::hypot(ex, ey) > 19 * s) continue;
			float d = std::hypot(i - cx, j - cy) / step, f = std::fabs(d - std::floor(d) - .5f) - .25f; put(i, j, c, std::clamp(f * step + .5f, 0.f, 1.f) * std::clamp(1.15f - d / 9, 0.f, 1.f)); }
	}
	// A picture, 4:3 however many lines it has, filling the box, with round corners; rough: single points, so its noise stays to be seen
	template <class F = void (*)(float *)> void image(Rect q, const uint32_t *p, int iw, int ih, float r, bool rough = false, F tone = [](float *) {}) {
		if (!p) { box(q, rgb8(0x343438), r); return; }
		const float X = q.x * s, Y = q.y * s, w_ = q.w * s, h_ = q.h * s, sc = std::max(w_ / 4, h_ / 3), kx = iw / (4 * sc), ky = ih / (3 * sc), ox = (4 * sc - w_) / 2, oy = (3 * sc - h_) / 2; r *= s;
		for (int j = std::floor(Y); j < Y + h_; j++) for (int i = std::floor(X); i < X + w_; i++) {
			float dx = std::fabs(i + .5f - X - w_ / 2) - w_ / 2 + r, dy = std::fabs(j + .5f - Y - h_ / 2) - h_ / 2 + r, cov = std::clamp(.5f - (std::hypot(std::max(dx, 0.f), std::max(dy, 0.f)) + std::min(std::max(dx, dy), 0.f) - r), 0.f, 1.f); if (cov <= 0) continue;
			float u = (i - X + ox) * kx, v = (j - Y + oy) * ky, c[3] = {}, n = 0;
			if (rough) { u = std::floor(u); v = std::floor(v); }
			const float eu = rough ? 1 : std::max(kx, 1.f), ev = rough ? 1 : std::max(ky, 1.f); if (!rough) { u += (kx - eu) / 2; v += (ky - ev) / 2; }
			for (int b = std::floor(v); b < v + ev; b++) for (int a = std::floor(u); a < u + eu; a++) {      // the part of each point that falls in here
				float f = (std::min(a + 1.f, u + eu) - std::max<float>(a, u)) * (std::min(b + 1.f, v + ev) - std::max<float>(b, v)); uint32_t t = p[std::clamp(b, 0, ih - 1) * iw + std::clamp(a, 0, iw - 1)]; c[0] += f * (t >> 16 & 255); c[1] += f * (t >> 8 & 255); c[2] += f * (t & 255); n += f; }
			for (float &z : c) z /= 255 * std::max(n, 1e-6f);
			tone(c); put(i, j, {c[0] * 255, c[1] * 255, c[2] * 255}, cov);
		}
	}
	const Glyph &glyph(int f, int size, int cp) {
		auto k = std::make_tuple(f, size, cp); auto it = cache.find(k); if (it != cache.end()) return it->second;
		Glyph g{}; float sc = stbtt_ScaleForMappingEmToPixels(&font[f], size); int adv, lsb; stbtt_GetCodepointHMetrics(&font[f], cp, &adv, &lsb); g.adv = adv * sc;
		uint8_t *b = stbtt_GetCodepointBitmap(&font[f], sc, sc, cp, &g.w, &g.h, &g.x, &g.y); if (b) { g.a.assign(b, b + g.w * g.h); stbtt_FreeBitmap(b, nullptr); }
		return cache[k] = g;
	}
	// align: 0 left, .5 centre, 1 right; y is the baseline; returns the width
	float text(float x, float y, const std::string &t, float size, Col c, int bold = 0, float align = 0, bool draw = true) {
		int z = lround(size * s); float sc = stbtt_ScaleForMappingEmToPixels(&font[bold], z), wd = 0; std::vector<std::pair<int, float>> run; int prev = 0;
		for (size_t i = 0; i < t.size();) {
			unsigned char b = t[i]; int cp = b, n = 1; if (b >= 0xe0) { cp = (b & 15) << 12 | (t[i + 1] & 63) << 6 | (t[i + 2] & 63); n = 3; } else if (b >= 0xc0) { cp = (b & 31) << 6 | (t[i + 1] & 63); n = 2; }
			if (prev) wd += stbtt_GetCodepointKernAdvance(&font[bold], prev, cp) * sc;
			run.push_back({cp, wd}); wd += glyph(bold, z, cp).adv; prev = cp; i += n;
		}
		if (draw) for (auto &[cp, at] : run) {
			const Glyph &g = glyph(bold, z, cp); int X = lround(x * s - wd * align + at) + g.x, Y = lround(y * s) + g.y;
			for (int j = 0; j < g.h; j++) for (int i = 0; i < g.w; i++) put(X + i, Y + j, c, g.a[j * g.w + i] / 255.f);
		}
		return wd / s;
	}
	float wrap(float x, float y, float width, const std::string &t, float size, Col c, float align = 0, int bold = 0) {   // returns the last baseline
		std::string line; size_t i = 0;
		while (i <= t.size()) {
			size_t e = std::min(t.find(' ', i), t.size()); std::string word = t.substr(i, e - i), tryl = line.empty() ? word : line + " " + word;
			if (!line.empty() && text(0, 0, tryl, size, c, bold, 0, false) > width) { text(x, y, line, size, c, bold, align); y += size * (bold ? 1.15f : 1.4f); line = word; } else line = tryl;
			i = e + 1;
		}
		text(x, y, line, size, c, bold, align); return y;
	}
	void pixels(std::vector<uint32_t> &o, int from = 0, int to = 1 << 30) const {
		o.resize(size_t(w) * h);
		for (size_t k = size_t(from) * w, e = size_t(std::min(to, h)) * w; k < e; k++) { const float *p = &px[k * 4]; float a = p[3], n = a > 0 ? 1 / a : 0; o[k] = uint32_t(a * 255 + .5f) << 24 | uint32_t(std::min(255.f, p[0] * n) + .5f) << 16 | uint32_t(std::min(255.f, p[1] * n) + .5f) << 8 | uint32_t(std::min(255.f, p[2] * n) + .5f); }
	}
};

// QR code, version 2-L, byte mode, up to 32 characters
static std::vector<std::vector<bool>> qr(const std::string &t) {
	const int n = 25; std::vector<std::vector<int>> m(n, std::vector<int>(n, -1)); std::vector<int> cw; std::string bits;
	auto add = [&](int v, int c) { for (int k = c - 1; k >= 0; k--) bits += char('0' + (v >> k & 1)); };
	if (t.size() > 32) return {};
	add(4, 4); add(t.size(), 8); for (unsigned char c : t) add(c, 8); add(0, 4);
	for (size_t i = 0; i + 8 <= bits.size(); i += 8) cw.push_back(std::stoi(bits.substr(i, 8), nullptr, 2));
	for (int k = 0; cw.size() < 34; k++) cw.push_back(k % 2 ? 0x11 : 0xec);
	int ex[255], lg[256] = {}; for (int k = 0, v = 1; k < 255; k++) { ex[k] = v; lg[v] = k; v <<= 1; if (v > 255) v ^= 0x11d; }
	auto mul = [&](int a, int b) { return a && b ? ex[(lg[a] + lg[b]) % 255] : 0; };
	std::vector<int> g{1}; for (int k = 0; k < 10; k++) { std::vector<int> h(g.size() + 1, 0); for (size_t j = 0; j < g.size(); j++) { h[j] ^= g[j]; h[j + 1] ^= mul(g[j], ex[k]); } g = h; }
	std::vector<int> r = cw; r.resize(44, 0); for (int k = 0; k < 34; k++) { int f = r[k]; for (int j = 0; j < 11; j++) r[k + j] ^= mul(g[j], f); }
	bits.clear(); for (int v : cw) add(v, 8); for (int k = 34; k < 44; k++) add(r[k], 8); add(0, 7);
	for (auto [R, C] : {std::pair<int, int>{0, 0}, {0, 18}, {18, 0}}) for (int y = -1; y < 8; y++) for (int x = -1; x < 8; x++)
		if (R + y >= 0 && R + y < n && C + x >= 0 && C + x < n) { int d = std::max(std::abs(y - 3), std::abs(x - 3)); m[R + y][C + x] = d == 0 || d == 1 || d == 3; }
	for (int y = -2; y < 3; y++) for (int x = -2; x < 3; x++) m[18 + y][18 + x] = std::max(std::abs(y), std::abs(x)) != 1;
	for (int k = 8; k < 17; k++) m[6][k] = m[k][6] = k % 2 == 0;
	int fmt = 8, v = fmt << 10; for (int k = 4; k >= 0; k--) if (v >> (k + 10) & 1) v ^= 0x537 << k;
	v = (fmt << 10 | v) ^ 0x5412;
	for (int k = 0; k < 15; k++) { int b = v >> k & 1; m[k < 6 ? k : k < 8 ? k + 1 : n - 15 + k][8] = b; m[8][k < 8 ? n - 1 - k : k == 8 ? 7 : 14 - k] = b; }
	m[17][8] = 1; size_t k = 0; bool up = true;
	for (int c = n - 1; c > 0; c -= 2, up = !up) { if (c == 6) c--; for (int q = 0; q < n; q++) { int y = up ? n - 1 - q : q; for (int x : {c, c - 1}) if (m[y][x] < 0) m[y][x] = (bits[k++] == '1') ^ ((y + x) % 2 == 0); } }
	std::vector<std::vector<bool>> o(n, std::vector<bool>(n)); for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) o[y][x] = m[y][x];
	return o;
}

static const struct { const char *name; int mhz[8]; } BANDS[] = {{"A", {5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725}}, {"B", {5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866}},
	{"E", {5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945}}, {"F", {5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880}}, {"R", {5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917}}};

// Turning the receiver on and off. The privileged part is a separate helper started through pkexec;
// when its input closes, for whatever reason, it gives Wi-Fi back.
struct Receiver {
	enum State { OFF, STARTING, ON, STOPPING }; std::atomic<State> state{OFF};
	std::string file, helper, error; std::mutex m; std::thread job, rt; int in = -1; pid_t pid = 0; bool external = false;
	std::string err() { std::lock_guard<std::mutex> l(m); return error; }
	void fail(const std::string &e) { std::lock_guard<std::mutex> l(m); error = e; }
	void start() {
		if (state != OFF) return;
		state = STARTING; died = false; fail(""); if (job.joinable()) job.join();
		job = std::thread([this] {
			external = !file.empty() || getenv("WIFI_FPV_AIR") || !access("/dev/mt7921_sdr", R_OK);
			if (!external && !elevate()) { release(); state = OFF; return; }
			halt = false; st.lock = 0; st.snr = 0; scan_pct = -1; { std::lock_guard<std::mutex> l(scr.m); std::fill(scr.px.begin(), scr.px.end(), 0xff000000u); scr.draw++; }
			state = ON; rt = std::thread([this] { int r = radio(file); if (r) { died = true; fail("It hung while receiving. Try again. If it won’t start, shut the computer down and unplug it for 30 seconds. A restart isn’t enough."); } ended = true; });
		});
	}
	std::atomic<bool> ended{false}, died{false};
	void stop() {
		if (state != ON) return;
		state = STOPPING; if (job.joinable()) job.join();
		job = std::thread([this] { halt = true; rt.join(); ended = false; rec.finish(); release(); st.lock = 0; state = OFF; });
	}
	void tell(const char *c) { if (in >= 0) { std::string s = std::string(c) + "\n"; if (write(in, s.data(), s.size()) < 0) {} } }
	void wait() { if (job.joinable()) job.join(); if (state == ON) stop(); if (job.joinable()) job.join(); }
private:
	bool elevate() {
		if (access(helper.c_str(), X_OK)) { fail("The receiver isn’t installed yet. Run install.sh first."); return false; }
		int a[2], b[2]; if (pipe2(a, O_CLOEXEC) || pipe2(b, O_CLOEXEC)) { fail("Out of file handles."); return false; }
		pid = fork();
		if (!pid) { setsid(); dup2(a[0], 0); dup2(b[1], 1); execlp("pkexec", "pkexec", helper.c_str(), (char *)nullptr); _exit(127); }
		close(a[0]); close(b[1]); in = a[1]; std::string line; char c; while (read(b[0], &c, 1) == 1 && c != '\n') line += c;
		out = b[0]; if (line == "READY") return true;
		fail(!line.rfind("ERROR ", 0) ? line.substr(6) : "The password was not entered, so nothing was changed."); return false;
	}
	void release() { if (in >= 0) close(in); in = -1; if (pid > 0) { char b[256]; while (read(out, b, sizeof b) > 0) {} close(out); waitpid(pid, nullptr, 0); } pid = 0; }
	int out = -1;
};

static std::string lan_ip() {
	int f = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(9); inet_pton(AF_INET, "192.0.2.1", &a.sin_addr); socklen_t n = sizeof a; char b[64] = "";
	if (!connect(f, (sockaddr *)&a, sizeof a) && !getsockname(f, (sockaddr *)&a, &n)) inet_ntop(AF_INET, &a.sin_addr, b, sizeof b);
	close(f); return b;
}
// Without the right Wi-Fi card there is nothing to start: say so, and say what card there is
static std::string missing_card() {
	const char *t = getenv("WIFI_FPV_PCI"); std::string dir = t ? t : "/sys/bus/pci/devices", other; bool any = false, mt7925 = false;	// WIFI_FPV_PCI: for tests
	auto hex = [](const std::string &f) { std::ifstream i(f); std::string s; i >> s; return (int)strtol(s.c_str(), nullptr, 16); };
	if (DIR *d = opendir(dir.c_str())) {
		while (dirent *e = readdir(d)) {
			if (e->d_name[0] == '.') continue;
			std::string p = dir + "/" + e->d_name; int v = hex(p + "/vendor"), id = hex(p + "/device"); any = true;
			if ((v == 0x14c3 && (id == 0x7922 || id == 0x0616 || id == 0x7961 || id == 0x0608)) || (v == 0x0b48 && id == 0x7922)) { closedir(d); return ""; }
			if (v == 0x14c3 && (id == 0x7925 || id == 0x0717)) mt7925 = true;
			if (hex(p + "/class") >> 8 == 0x0280) other = v == 0x8086 ? "an Intel" : v == 0x10ec ? "a Realtek" : v == 0x168c || v == 0x17cb ? "a Qualcomm" : v == 0x14e4 ? "a Broadcom" : v == 0x14c3 ? "a different MediaTek" : "another";
		}
		closedir(d);
	}
	if (!any) return "";
	if (mt7925) {
		return !t && !access("/usr/local/lib/wifi-fpv/tools/mt7925-mode", F_OK) ? "" : "It has a MediaTek MT7925 Wi-Fi card. Support for it is experimental and has to be switched on: see the README.";
	}
	return (other.empty() ? std::string("It has no built-in Wi-Fi card that this app can use.") : "It has " + other + " Wi-Fi card.") + " Receiving needs a MediaTek MT7922 (also sold as AMD RZ616) or MT7921.";
}
static bool online_by_wifi() {                                        // would starting cut this computer off?
	std::ifstream f("/proc/net/route"); std::string l, best; int bm = 1 << 30; std::getline(f, l);
	while (std::getline(f, l)) { char d[32]; unsigned dst; int met; if (sscanf(l.c_str(), "%31s %x %*x %*x %*d %*d %d", d, &dst, &met) == 3 && !dst && met < bm) { bm = met; best = d; } }
	return !best.empty() && !access(("/sys/class/net/" + best + "/wireless").c_str(), F_OK);
}

// What is done to the picture. noise: 0 off, 1 simple, 2 AI
struct Opt { bool whole = false, sync = false, smooth = false, vivid = false, sharp = false; int noise = 1; bool operator==(const Opt &o) const { return whole == o.whole && sync == o.sync && smooth == o.smooth && vivid == o.vivid && sharp == o.sharp && noise == o.noise; } };
static const Opt PRESET[2] = {{}, {true, true, true, true, true, 2}};
static const char *const MODE[2] = {"Low delay", "Spectate"};
// The two modes: Low delay draws every line as it arrives, Spectate whole pictures. Each remembers how its picture should look
struct Set { Opt o; float sharp = 1, vivid = 1, bright = 0; bool colour = true; };
static const char *const LOOK[5] = {"As received", "Natural", "Vivid", "Bright", "Black and white"};

struct Ui {
	Receiver rx; Canvas cv; SDL_Window *win = nullptr; SDL_Renderer *r = nullptr; SDL_Texture *vid = nullptr, *ovl = nullptr;
	enum Page { HOME, WATCH } page = HOME;                              // choosing whom to watch; watching
	int band = 4, vh = 0, port; int sheet = 0; bool full = false, wifi = false, shared = false, more = false; std::string ip, toast; double ttoast = 0, moved = 0, trec = 0; std::string conf;
	struct Hit { Rect q; int id; bool on; }; std::vector<Hit> hits; int hot = -1, focus = -1, press = -1; std::vector<uint32_t> buf;
	std::string nocard; int after = 0; bool cansearch = true;           // after: what to do once the receiver runs: 1 search, 2 watch
	enum { POWER = 1, FIND, RECORD, PHONE, FULL, UNSHARE, SIGNAL, MEASURE, PHOTO, COLOUR, NOISE, RESETSIG, PICTURE, COMPARE, SYNC, MOTION, VIVID, SHARP, NOISE0, NOISE1, NOISE2, MODE0, MODE1, SPLIT, HOWSHARP, HOWVIVID, BRIGHT, BACK, CHANNEL, MORE, RESET, STAY0, STAY1, LOOK0 = 60, BAND = 100, CHAN = 200, CARD = 300, GRID = 400 };
	enum { NONE, SPHONE, SSIGNAL, SPICTURE, SCHANNEL };                 // what is open above the bar
	static constexpr float BARW = 884, BARH = 64;

	void say(const std::string &t) {
		toast = t; ttoast = now() + 5; const char *h = getenv("HOME"); size_t i;
		if (h && strlen(h) > 1 && (i = toast.find(h)) != std::string::npos) toast.replace(i, strlen(h), "~");
	}
	Opt opt; Set sets[2] = {{PRESET[0]}, {PRESET[1]}}; int mode = 0;
	Set &set() { return sets[mode]; }
	// The first three lines are what older versions read, the last two are the modes
	void save() {
		std::ofstream f(conf); const Set &s = set(); f << want_mhz << " " << band << " " << s.o.whole << " " << s.o.smooth << " " << s.o.vivid << " " << (s.o.noise == 2) << " " << s.o.sharp << "\n";
		f << "mode " << (s.o == PRESET[mode] ? mode : 2) << " " << s.o.whole << " " << s.o.sync << " " << s.o.smooth << " " << s.o.vivid << " " << s.o.sharp << " " << s.o.noise << "\nlook " << s.sharp << " " << s.vivid << " " << s.bright << "\n";
		for (int k = 0; k < 2; k++) { const Set &q = sets[k]; f << (k ? "spectate " : "lowdelay ") << (k == mode) << " " << q.o.sync << " " << q.o.smooth << " " << q.o.vivid << " " << q.o.sharp << " " << q.o.noise << " " << q.sharp << " " << q.vivid << " " << q.bright << " " << q.colour << "\n"; }
	}
	void restore() {
		std::ifstream f(conf); std::string l; if (!std::getline(f, l)) return;
		std::istringstream a(l); int m, b, s = 0, mo = 0, vi = 0, ai = 1, sh = 1; if (!(a >> m >> b) || m < 5640 || m > 5945 || b < 0 || b > 4) return;
		if (!mhz_given) want_mhz = m;
		band = b; a >> s >> mo >> vi >> ai >> sh; mode = s == 1; bool own = false;
		while (std::getline(f, l)) {
			std::istringstream q(l); std::string w; q >> w; auto ok = [](float v, float lo) { return v >= lo && v <= 1.5f; };
			if (w == "mode" && !own) { int k; Opt o; if (q >> k >> o.whole >> o.sync >> o.smooth >> o.vivid >> o.sharp >> o.noise && k >= 0 && k < 3 && o.noise >= 0 && o.noise < 3) { mode = k == 2 ? o.whole : k; if (k == 2) sets[mode].o = o; } }        // Custom, up to 24 December 2026
			else if (w == "look" && !own) { float x, v, h; if (q >> x >> v >> h && ok(x, 0) && ok(v, 0) && ok(h, -1)) for (auto &z : sets) { z.sharp = x; z.vivid = v; z.bright = h; } }
			else if (w == "lowdelay" || w == "spectate") {
				own = true; int k = w == "spectate"; bool me; Set z; z.o.whole = k; if (!(q >> me >> z.o.sync >> z.o.smooth >> z.o.vivid >> z.o.sharp >> z.o.noise >> z.sharp >> z.vivid >> z.bright >> z.colour) || z.o.noise < 0 || z.o.noise > 1 + k || !ok(z.sharp, 0) || !ok(z.vivid, 0) || !ok(z.bright, -1)) continue;
				sets[k] = z; if (me) mode = k; }
		}
		sets[0].o = {false, false, false, sets[0].o.vivid, false, std::min(sets[0].o.noise, 1)}; sets[1].o.whole = true;
	}
	// what the Signal panel shows: the last minute, the worst moment, and how often the picture was lost
	struct Sig { std::deque<float> h; float low = 99; int lost = 0; bool had = false, weak = false; double next = 0; } sig;
	int lat_n = -1;                                                     // flashes seen in the last delay measurement; -1: never tried
	void sample(double t) {
		if (t < sig.next) return;
		sig.next = t + .5; bool l = st.lock; float v = st.snr; bool busy = scan_pct >= 0 || want_scan;
		if (busy || page == HOME) { sig = {}; sig.next = t + .5; return; }
		if (l) { sig.low = std::min(sig.low, v); sig.weak = v < (sig.weak ? 18 : 14); } else sig.weak = false;   // about where colour starts to fade
		if (sig.had && !l) sig.lost++;
		sig.had = l; if (!l && sig.h.empty()) return;
		sig.h.push_back(l ? v : -1); if (sig.h.size() > 121) sig.h.pop_front();
	}
	// Everything goes through here: sets the switches the other threads look at. Drawing line by line is the fastest; the rest: see spectate.h
	void apply(const Opt &o) {
		opt = o; if (o.whole && o.noise == 2) spec.ai(dir_, ai_size); wholepic = o.whole; smoothmotion = o.smooth; vivid = o.vivid; sharpen = o.sharp; denoise = o.noise > 0; ai_on = o.whole && o.noise == 2 && spec.which >= 0; if (r) vsync();
	}
	void apply() { const Set &s = set(); sharpness = s.sharp; vividness = s.vivid; brightness = s.bright; colour = s.colour; apply(s.o); }
	void choose(int m, bool tell = true) {
		mode = m; apply(); save(); if (!tell) return;
		int c = lround(cost()); say(m ? "Spectate: the best picture" + (c ? ", about " + std::to_string(c) + " ms later" : std::string()) : "Low delay: for flying");
	}
	// A look: everything that changes how the picture looks, and nothing that changes when it shows
	Set look(int k) const { Set s; s.o = sets[mode].o; bool w = mode; s.o.noise = k ? 1 + w : 0; s.o.sharp = w && k; s.o.vivid = k > 1; s.bright = k == 3 ? .35f : 0; s.colour = k != 4; return s; }
	int which() { const Set &a = set(); for (int k = 0; k < 5; k++) { Set b = look(k); if (a.o == b.o && a.colour == b.colour && std::fabs(a.bright - b.bright) < .005f && (!a.o.sharp || a.sharp == b.sharp) && (!a.o.vivid || a.vivid == b.vivid)) return k; } return -1; }
	void toggle(int id) {
		Set &s = set(); Opt &o = s.o; std::string t; auto word = [](bool on) { return on ? " on" : " off"; };
		if (!mode && (id == SYNC || id == MOTION || id == SHARP || id == NOISE2)) { say("That is part of Spectate"); return; }
		if (id == SYNC) { o.sync = !o.sync; t = std::string("No tearing") + word(o.sync); }
		else if (id == MOTION) { o.smooth = !o.smooth; t = std::string("Smooth motion") + word(o.smooth); if (o.smooth && hz() < 63) t += ", but it needs a monitor faster than 60 Hz"; }
		else if (id == VIVID) { o.vivid = !o.vivid; t = std::string("Vivid colour") + word(o.vivid); }
		else if (id == SHARP) { o.sharp = !o.sharp; t = std::string("Sharp edges") + word(o.sharp); }
		else if (id == COLOUR) { s.colour = !s.colour; t = s.colour ? "Colour" : "Black and white"; }
		else { bool ai = mode && !(spec.tried && spec.which < 0); o.noise = id == NOISE ? (o.noise + 2 + !ai) % (2 + ai) : id - NOISE0; t = o.noise == 2 ? "Noise reduction by AI" : o.noise ? "Simple noise reduction" : "Noise reduction off"; }
		apply(); save(); say(o.noise == 2 && spec.which < 0 && id >= NOISE0 && id <= NOISE2 ? ai_size == "off" ? "AI is switched off (--ai off)" : "AI is too slow on this computer, so noise reduction stays simple" : t);
	}
	// The sliders. All the way to the left is off; two thirds, or the middle for brightness, is as designed, and the handle sticks a little there
	float dialled(int id) { const Set &s = set(); return id == HOWSHARP ? (s.o.sharp ? s.sharp : 0) : id == HOWVIVID ? (s.o.vivid ? s.vivid : 0) : s.bright; }
	static float place(int id, float v) { return id == BRIGHT ? (v + 1) / 2 : v / 1.5f; }        // value -> 0..1 along the slider
	void slide(int id, float p) {
		p = std::clamp(p, 0.f, 1.f); float mid = id == BRIGHT ? .5f : 2 / 3.f; if (std::fabs(p - mid) < .025f) p = mid; Set &s = set();
		if (id == BRIGHT) s.bright = 2 * p - 1; else { bool on = p > .03f; (id == HOWSHARP ? s.o.sharp : s.o.vivid) = on; if (on) (id == HOWSHARP ? s.sharp : s.vivid) = 1.5f * p; }
		apply();
	}
	int drag = -1; Rect track[3] = {};
	bool canslide(int id) const { return spec.ok && (mode || id != HOWSHARP); }
	// about how much later the picture shows because of one thing, in ms; "about": only Measure knows
	enum { WHOLE = -1 };
	float cost(int id) {
		float field = st.lines > 290 ? 20 : 16.7f, wait = 1000 / hz(); bool ai = spec.which >= 0;
		if (id == WHOLE) return field / 2 + 1.7f;                         // the top line waits for the bottom one; then putting it together
		if (id == SYNC) return wait / 2;
		if (id == MOTION) return hz() < 63 ? 0 : field / 2 + wait / 2;
		if (id == NOISE2) return ai ? spec.nets[spec.which].ms + (float)spec.find_ms : spec.tried ? 0 : 3;
		if (id == SHARP) return opt.noise == 2 && ai ? spec.sharp.ms : 1;
		return 0;
	}
	float cost() { return opt.whole * cost(WHOLE) + opt.sync * cost(SYNC) + opt.smooth * cost(MOTION) + (opt.noise == 2) * cost(NOISE2) + opt.sharp * cost(SHARP); }
	void (*glfinish)() = nullptr; bool finish = false, synced = false; Spectate spec; std::string dir_;
	void vsync() {
		glfinish = nullptr; finish = opt.whole || opt.sync; synced = false; SDL_RendererInfo i;
#if SDL_VERSION_ATLEAST(2, 0, 18)
		synced = !SDL_RenderSetVSync(r, opt.sync) && opt.sync;
#endif
		if (!SDL_GetRendererInfo(r, &i) && !strncmp(i.name, "opengl", 6)) glfinish = (void (*)())SDL_GL_GetProcAddress("glFinish");
	}
	void present() { SDL_RenderPresent(r); if (glfinish && (finish || lat.on)) glfinish(); }   // finish: don't let the graphics driver queue frames
	float hz() { SDL_DisplayMode d; int k = SDL_GetWindowDisplayIndex(win); return testhz ? testhz : k >= 0 && !SDL_GetCurrentDisplayMode(k, &d) && d.refresh_rate > 0 ? d.refresh_rate : 60; }
	// Delay measurements: one of what is on now, or a row of settings, one after another
	struct Job { std::string name; Opt o; }; std::vector<Job> jobs; size_t job = 0; struct Res { std::string name; double ms, fast; int n; double own; }; std::vector<Res> res; bool cancel = false;
	double part = 0; int parts = 0; uint64_t lasttop = 0;                // own share of the delay: from the samples of a line to the moment the monitor gets it
	std::string label() const {                                         // what is on now; by its parts where it isn't a mode as designed
		if (opt == PRESET[mode] || !mode) return MODE[mode];
		std::string s; auto add = [&](bool on, const char *n) { if (on) s += (s.empty() ? "" : ", ") + std::string(n); }; bool ai = opt.noise == 2 && spec.which >= 0;
		add(!ai && !opt.sharp && !opt.smooth, "Whole pictures"); add(ai, "AI"); add(opt.sharp, "Sharp"); add(opt.smooth, "Smooth"); add(opt.sync, "No tearing"); add(opt.vivid, "Vivid"); add(!opt.noise, "noise off"); return s;
	}
	void measure(bool all) {
		if (rx.state != Receiver::ON || !jobs.empty()) return;
		if (!st.lock) { say("No picture yet, so there is nothing to measure"); return; }
		job = 0; cancel = false; if (!all) { jobs = {{label(), opt}}; return; }
		jobs = {{"Low delay", PRESET[0]}, {"Whole pictures", {true, false, false, false, false, 1}}}; spec.ai(dir_, ai_size); if (spec.which >= 0) { jobs.push_back({"with AI", {true, false, false, false, false, 2}}); jobs.push_back({"with AI, Sharp", {true, false, false, false, true, 2}}); jobs.push_back({"with AI, Sharp, No tearing", {true, true, false, false, true, 2}}); } else jobs.push_back({"with No tearing", {true, true, false, false, false, 1}});
		jobs.push_back({"Spectate", PRESET[1]});
	}
	void tune(int m) { sig = {}; want_mhz = m; if (scan_pct >= 0) scan_stop = true; if (rx.state != Receiver::ON) st.mhz = m; save(); }
	static std::string name(int m, int first = 4) {                     // R8, or the frequency where it has no name; bands other pilots use most come first
		for (int b : {first, 4, 3, 0, 2, 1}) for (int k = 0; k < 8; k++) if (BANDS[b].mhz[k] == m) return std::string(BANDS[b].name) + std::to_string(k + 1);
		return std::to_string(m);
	}
	void aband(int m) { for (int b : {band, 4, 3, 0, 2, 1}) for (int k : BANDS[b].mhz) if (k == m) { band = b; return; } }
	void watch(int m) { if (m >= 0 && m != mode) choose(m, false); if (rx.state == Receiver::ON) { page = WATCH; sheet = 0; focus = -1; moved = now() + 2; } else { after = 2; act(POWER); } }
	void home() { keep(); page = HOME; sheet = 0; split = false; focus = -1; }
	// The picture of the channel that is on now, for the start screen
	double tkeep = 0;
	void keep() {
		if (rx.state != Receiver::ON || scan_pct >= 0 || !st.lock || st.mhz != want_mhz) return;
		std::lock_guard<std::mutex> g(onair.m); auto i = std::find_if(onair.list.begin(), onair.list.end(), [](Heard &q) { return q.mhz == st.mhz; });
		if (i == onair.list.end()) { if (page == HOME) return; onair.list.insert(onair.list.begin(), Heard{}); i = onair.list.begin(); i->mhz = st.mhz; }
		std::lock_guard<std::mutex> l(scr.m); i->px = std::make_shared<std::vector<uint32_t>>(scr.px.begin(), scr.px.begin() + W * scr.h); i->h = scr.h; i->snr = st.snr; onair.ver++;
	}
	void act(int id) {
		bool on = rx.state == Receiver::ON, scan = scan_pct >= 0;
		if (id == POWER) { if (!nocard.empty() && !on) return; if (on) { if (shared) share(false); page = HOME; sheet = 0; rx.stop(); } else { sig = {}; wifi = online_by_wifi(); { std::lock_guard<std::mutex> g(onair.m); onair.list.clear(); onair.ver++; } if (!cansearch) after = 2; rx.start(); } }
		else if (id == FIND) { if (scan) { scan_stop = true; return; } if (rx.state == Receiver::OFF) { after = 1; act(POWER); } else if (on && cansearch) { home(); scan_found = 0; for (auto &p : scan_pow) p = -200; scan_stop = false; scan_pct = 0; finding = true; want_scan = true; } }
		else if (id == BACK) home();
		else if (id == RECORD && on) want_rec = true;
		else if (id == PHONE && on) { if (sheet == SPHONE) sheet = 0; else { sheet = SPHONE; share(true); } }
		else if (id == SIGNAL && on) sheet = sheet == SSIGNAL ? 0 : SSIGNAL;
		else if (id == CHANNEL) sheet = sheet == SCHANNEL ? 0 : SCHANNEL;
		else if (id == PICTURE) { sheet = sheet == SPICTURE ? 0 : SPICTURE; if (sheet) shoot(); } else if (id == MORE) more = !more;
		else if (id == SPLIT) { if (mode) { split = !split; ttoast = 0; } else say("Comparing is part of Spectate"); }
		else if ((id == MEASURE || id == COMPARE) && on) { page = WATCH; measure(id == COMPARE); }
		else if (id == PHOTO && on) say(snapshot());
		else if (id == RESETSIG) sig = {}; else if (id == MODE0 || id == MODE1) choose(id - MODE0);
		else if (id == RESET) { set() = Set{PRESET[mode]}; apply(); save(); say(std::string(MODE[mode]) + " is as it was at first"); }
		else if (id >= LOOK0 && id < LOOK0 + 5) { set() = look(id - LOOK0); apply(); save(); }
		else if (id == NOISE || id == COLOUR || (id >= SYNC && id <= NOISE2)) toggle(id);
		else if (id == UNSHARE) { share(false); sheet = 0; }
		else if (id == FULL) { full = !full; SDL_SetWindowFullscreen(win, full ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0); }
		else if (id == STAY0 || id == STAY1) watch(id - STAY0);
		else if (id >= GRID) { band = (id - GRID) / 8; tune(BANDS[band].mhz[(id - GRID) % 8]); if (page == HOME) watch(-1); }
		else if (id >= CARD) { int k = (id - CARD) / 3, m = (id - CARD) % 3 - 1, f = 0; { std::lock_guard<std::mutex> g(onair.m); if (k < (int)onair.list.size()) f = onair.list[k].mhz; } if (f) { if (f != want_mhz || scan) tune(f); aband(f); watch(m); } }
		else if (id >= CHAN) { tune(BANDS[band].mhz[id - CHAN]); if (page == HOME) watch(-1); }
		else if (id >= BAND && id < BAND + 5) band = id - BAND;
	}
	bool finding = false;
	void share(bool on) {
		if (on == shared) return;
		if (on) { ip = lan_ip(); if (ip.empty() || !lan_open(ip, port)) { ip.clear(); return; } rx.tell("lan-on"); shared = true; } else { rx.tell("lan-off"); lan_close(); shared = false; }
	}

	// ---- colours: the start screen follows the desktop, light or dark; what lies over the picture is always dark
	struct Theme { Col bg, tile, ink, soft, blue, on; };
	static constexpr Theme LIGHT{rgb8(0xffffff), rgb8(0xe9ebef), rgb8(0x101418), rgb8(0x4a525b), rgb8(0x1746e0), rgb8(0xffffff)}, DARK{rgb8(0x0f1012), rgb8(0x212429), rgb8(0xf4f5f7), rgb8(0xb1b6bd), rgb8(0x2f5cf0), rgb8(0xffffff)};
	static constexpr Theme OVER{rgb8(0x111113, .9f), rgb8(0x343438), rgb8(0xffffff), rgb8(0xc2c2c8), rgb8(0xffffff), rgb8(0x111113)}; static constexpr Col RED = rgb8(0xff4438), HOT = rgb8(0xffffff, .12f);
	const Theme *T = &DARK, *desk = &DARK;
	static bool darkdesk() {                                            // GNOME and most others keep it here
		if (const char *e = getenv("WIFI_FPV_THEME")) return *e == 'd';
		FILE *p = popen("timeout 1 gsettings get org.gnome.desktop.interface color-scheme 2>/dev/null", "r"); char b[64] = ""; if (p) { if (!fgets(b, sizeof b, p)) *b = 0; pclose(p); } return !strstr(b, "light") && !strstr(b, "default");
	}
	enum Icon { IBACK, IDOWN, ITUNE, IPHONE, IFULL, IFIND, ICLOSE };
	void icon(Icon i, float x, float y, Col c, float z = 20) {           // x, y: the middle; drawn on a 24 x 24 grid
		float k = z / 24, wd = 1.9f; auto l = [&](float a, float b, float d, float e) { cv.line(x + (a - 12) * k, y + (b - 12) * k, x + (d - 12) * k, y + (e - 12) * k, wd, c); }; auto o = [&](float a, float b, float q) { cv.box({x + (a - 12 - q) * k, y + (b - 12 - q) * k, 2 * q * k, 2 * q * k}, c, q * k, wd); };
		if (i == IBACK) { l(15, 5, 8, 12); l(8, 12, 15, 19); } else if (i == IDOWN) { l(6, 9, 12, 15); l(12, 15, 18, 9); } else if (i == ICLOSE) { l(6, 6, 18, 18); l(6, 18, 18, 6); }
		else if (i == ITUNE) { l(3, 7, 12, 7); o(15.5f, 7, 3); l(19, 7, 21, 7); l(3, 17, 5, 17); o(8.5f, 17, 3); l(12, 17, 21, 17); }
		else if (i == IPHONE) { cv.box({x - 6 * k, y - 10 * k, 12 * k, 20 * k}, c, 2.6f * k, wd); l(11, 18, 13, 18); }
		else if (i == IFULL) { l(4, 9, 4, 4); l(4, 4, 9, 4); l(20, 9, 20, 4); l(20, 4, 15, 4); l(4, 15, 4, 20); l(4, 20, 9, 20); l(20, 15, 20, 20); l(20, 20, 15, 20); }
		else if (i == IFIND) { o(10.5f, 10.5f, 6.5f); l(15.3f, 15.3f, 20.5f, 20.5f); }
	}
	void ring(Rect q, float r) { cv.box({q.x - 3, q.y - 3, q.w + 6, q.h + 6}, T == &OVER ? OVER.ink : T->ink, r + 3, 2); }
	void hit(Rect q, int id, bool on = true) { hits.push_back({q, id, on}); }
	// A button with words. How: 0 quiet, 1 the main thing to press, 2 chosen
	void key(Rect q, int id, const std::string &t, int how = 0, bool on = true, float z = 16, float r = -1) {
		if (r < 0) r = q.h / 2;
		bool h = hot == id && on; Col bg = how == 1 ? T->blue : how == 2 ? T->ink : T->tile, fg = how == 1 ? T->on : how == 2 ? T->bg : T->ink; if (how == 2 && T == &OVER) fg = OVER.on;
		if (!on) fg.a = .45f;
		cv.box(q, bg, r); if (h) cv.box(q, how == 1 || T == &OVER ? rgb8(how == 1 && T == &OVER ? 0x000000 : 0xffffff, .13f) : rgb8(T == &LIGHT ? 0x000000 : 0xffffff, .1f), r);
		cv.text(q.x + q.w / 2, q.y + q.h / 2 + z * .35f, t, z, fg, how > 0, .5f); if (focus == id) ring(q, r); hit(q, id, on);
	}
	void round(float x, float y, int id, Icon i, bool lit = false, bool on = true) {      // a round one with an icon, 44 across
		Rect q{x, y, 44, 44}; if (lit) cv.box(q, T->ink, 22); else if (hot == id && on) cv.box(q, T == &OVER ? HOT : T->tile, 22); Col c = lit ? T->on : T->ink; if (!on) c.a = .45f; icon(i, x + 22, y + 22, c); if (focus == id) ring(q, 22); hit(q, id, on);
	}
	static const char *strong(float s) { return s >= 28 ? "strong" : s >= 18 ? "fair" : "weak"; }

	// ---- the start screen: who is on air
	void card(Rect q, const Heard &a, int k, bool big) {                 // q: its picture
		int id = CARD + 3 * k; cv.image(q, a.px ? a.px->data() : nullptr, W, a.h, big ? 20 : 16); if (hot == id) cv.box(q, T->ink, big ? 20 : 16, 3); if (focus == id) ring(q, big ? 20 : 16); hit(q, id);
		char b[48]; float y = q.y + q.h;
		if (big) { snprintf(b, sizeof b, "%s, %.0f dB", strong(a.snr), a.snr); cv.text(q.x, y + 42, name(a.mhz, band), 32, T->ink, 1); cv.text(q.x, y + 64, b, 15, T->soft); key({q.x + q.w - 226, y + 18, 112, 48}, id + 1, MODE[0], 1, true, 17); key({q.x + q.w - 106, y + 18, 106, 48}, id + 2, MODE[1], 1, true, 17); }
		else { snprintf(b, sizeof b, q.w > 190 ? "%s, %.0f dB" : "%.0s%.0f dB", strong(a.snr), a.snr); cv.text(q.x, y + 28, name(a.mhz, band), 22, T->ink, 1); cv.text(q.x + q.w, y + 28, b, 14, T->soft, 0, 1); float w = (q.w - 8) / 2; for (int m = 0; m < 2; m++) key({q.x + m * (w + 8), y + 42, w, 42}, id + 1 + m, MODE[m], 0, true, w > 90 ? 15 : 14); }
	}
	void picker(Rect q) {                                               // a channel by hand: starts watching at once
		cv.box(q, T->tile, 20); float x = q.x + 22, w = q.w - 44, y = q.y + 22; int cur = want_mhz; bool tall = q.h > 270; cv.text(x, y + 15, "Or pick a channel yourself", 17, T->ink, 1);
		int over = hot >= CHAN && hot < CHAN + 8 ? BANDS[band].mhz[hot - CHAN] : cur; cv.text(x + w, y + 15, std::to_string(over) + " MHz", 14, T->soft, 0, 1);
		auto cell = [&](Rect c, int id, const std::string &t, bool me, const std::string &under) {
			cv.box(c, me ? T->ink : T->bg, 12); if (hot == id && !me) cv.box(c, T->ink, 12, 2); Col f = me ? T->bg : T->ink; float m = c.x + c.w / 2, v = c.y + c.h / 2; cv.text(m, under.empty() ? v + 7 : v + 1, t, under.empty() ? 19 : 21, f, 1, .5f); if (!under.empty()) { f.a = .8f; cv.text(m, v + 20, under, 13, f, 0, .5f); } if (focus == id) ring(c, 12); hit(c, id); };
		y += 30; float g = 6, bh = tall ? 46 : 44, cw = (w - 4 * g) / 5; for (int b = 0; b < 5; b++) cell({x + b * (cw + g), y, cw, bh}, BAND + b, BANDS[b].name, b == band, "");
		y += bh + (tall ? 14 : 8); int per = tall ? 2 : 8; cw = (w - (per - 1) * g) / per; float ch = tall ? (q.y + q.h - 22 - y - 3 * g) / 4 : 44;
		for (int k = 0; k < 8; k++) { int m = BANDS[band].mhz[k]; cell({x + k % per * (cw + g), y + k / per * (ch + g), cw, ch}, CHAN + k, tall ? std::string(BANDS[band].name) + std::to_string(k + 1) : std::to_string(k + 1), m == cur, tall ? std::to_string(m) : ""); }
	}
	void hero(Rect q, const std::string &a, const std::string &b, const char *button, const std::string &c = "") {      // the large tile, while there is nobody to show
		bool blue = button; cv.box(q, blue ? T->blue : T->tile, 20); if (blue) cv.waves(q, q.x + q.w * .82f, q.y + q.h * .78f, 46, rgb8(0xffffff, .09f)); if (blue && hot == FIND) cv.box(q, rgb8(0xffffff, .07f), 20); Col f = blue ? T->on : T->ink, s = f; s.a = .86f; float x = q.x + 32, w = q.w - 64, y = cv.wrap(x, q.y + 62, w, a, 34, f, 0, 1); y = cv.wrap(x, y + 36, w, b, 17, s); if (!c.empty()) cv.wrap(x, y + 34, w, c, 15, s);
		if (blue) { Rect k{x, q.y + q.h - 32 - 54, std::min(w, 220.f), 54}; cv.box(k, rgb8(0xffffff), 27); icon(IFIND, k.x + 34, k.y + 27, LIGHT.blue, 22); cv.text(k.x + 56, k.y + 33.5f, button, 18, LIGHT.blue, 1); if (focus == FIND) cv.box({k.x - 4, k.y - 4, k.w + 8, k.h + 8}, rgb8(0xffffff), 31, 2); hit(q, FIND); }
	}
	void start(float W0, float H0) {
		cv.box({0, 0, W0, H0}, T->bg); auto s = rx.state.load(); bool on = s == Receiver::ON, off = s == Receiver::OFF, busy = on && (scan_pct >= 0 || want_scan); std::vector<Heard> a; { std::lock_guard<std::mutex> g(onair.m); a = onair.list; } if (!on) a.clear();
		int n = std::min<int>(a.size(), 8); const float top = 112, foot = 92, avail = H0 - top - foot; float C = std::min(W0 - 80, 1360.f), x0 = (W0 - C) / 2, w1 = 0, wr = 0;
		if (n < 4) { w1 = std::min(C * (n > 1 ? .47f : .56f), (avail - 76) * 4 / 3); wr = std::min(C - w1 - 20, w1 * (n > 1 ? 1.12f : .82f)); C = w1 + 20 + wr; x0 = (W0 - C) / 2; }
		std::string err = rx.err(), head = busy ? "Looking for drones" : n > 1 ? std::to_string(n) + " drones on air" : n ? "One drone on air" : !nocard.empty() ? "Wi-Fi FPV" : "Who’s flying?"; cv.text(x0, 76, head, W0 < 1100 ? 40 : 46, T->ink, 1);
		if (on && cansearch) { float w = busy ? 104 : 136; Rect q{x0 + C - w, 40, w, 46}; key(q, FIND, busy ? "Stop" : "      Look again", 0); if (!busy) icon(IFIND, q.x + 25, q.y + 23, T->ink, 18); }
		if (busy) { cv.box({x0, 96, C, 4}, T->tile, 2); cv.box({x0, 96, std::max(4.f, C * std::max(0, (int)scan_pct) / 100), 4}, T->blue, 2); }
		if (n >= 4) {                                                      // many: all alike
			int per = n > 6 ? 4 : n > 4 ? 3 : 2; float g = 20, w = std::min((C - (per - 1) * g) / per, ((avail - g) / 2 - 84) * 4 / 3), all = per * (w + g) - g, x1 = n == 4 ? x0 : x0 + (C - all) / 2; for (int k = 0; k < n; k++) card({x1 + k % per * (w + g), top + k / per * (w * .75f + 84 + g), w, w * .75f}, a[k], k, false);
			if (n == 4) picker({x0 + all + g, top, C - all - g, 2 * (w * .75f + 84) + g});
		} else {
			const float pick = 178, w2 = (wr - 20) / 2, h = n > 1 ? std::max(w1 * .75f + 76, w2 * .75f + 84 + 20 + pick) : std::max(w1 * .75f + 76, 400.f), y = top + std::clamp((avail - h) / 3, 0.f, 40.f); Rect big{x0, y, w1, w1 * .75f}, col{x0 + w1 + 20, y, wr, h}, left{x0, y, w1, h};
			if (n) card(big, a[0], 0, true);
			else if (!nocard.empty()) hero(left, "This computer can’t receive", nocard, nullptr);
			else if (s == Receiver::STARTING) hero(left, "Switching the card over", "Enter your password if you’re asked for it.", nullptr);
			else if (s == Receiver::STOPPING) hero(left, "Giving Wi-Fi back", rx.died ? "The card hung, so this can take up to 20 seconds." : "This takes a few seconds.", nullptr);
			else if (busy) { char b[48]; snprintf(b, sizeof b, "Now %d MHz", (int)st.mhz); hero(left, "Listening on every channel", "Drones appear here as they are found. You can choose one before the search is over.", nullptr, b); }
			else if (!err.empty()) hero(left, rx.died ? "The card stopped answering" : "Couldn’t start", err, cansearch ? "Try again" : nullptr);
			else if (on) hero(left, "Nobody found", "Is the transmitter on, and set to an analog 5.8 GHz channel? Very weak ones can still be opened by hand.", "Look again");
			else hero(left, cansearch ? "See who is on air" : "Play the recording", cansearch ? "Checks every channel and shows a picture from each drone." : "", cansearch ? "Find drones" : "Start", wifi ? "This computer is online through the same Wi-Fi card, so this cuts its internet until you stop." : "This turns off the computer’s Wi-Fi and Bluetooth. They come back when you stop.");
			if (n > 1) {
				for (int k = 1; k < n; k++) card({col.x + (k - 1) * (w2 + 20), y, w2, w2 * .75f}, a[k], k, false);
				if (n == 2) { Rect q{col.x + w2 + 20, y, w2, w2 * .75f}; cv.box(q, T->tile, 16); cv.wrap(q.x + 18, q.y + 34, q.w - 36, busy ? "Still looking" : "Nobody else found", 16, T->soft, 0, 1); }
				picker({col.x, y + h - pick, wr, pick});
			} else if (n || busy) picker(col);
			else {                                                         // the channel from last time, one press away
				float t = h - pick - 20; Rect q{col.x, y, wr, t}; cv.box(q, T->tile, 20); bool can = nocard.empty() && (on || off); cv.text(q.x + 22, q.y + 37, "Last time", 17, T->ink, 1); cv.text(q.x + 22, q.y + t / 2 + 14, name(want_mhz, band), 52, T->ink, 1); cv.text(q.x + wr - 22, q.y + 37, std::to_string((int)want_mhz) + " MHz", 14, T->soft, 0, 1);
				float w = (wr - 44 - 8) / 2; for (int m = 0; m < 2; m++) { Rect k{q.x + 22 + m * (w + 8), q.y + t - 22 - 48, w, 48}; bool me = m == mode; cv.box(k, me && can ? T->ink : T->bg, 24); if (hot == STAY0 + m) cv.box(k, T->ink, 24, 2); Col f = me && can ? T->bg : T->ink; if (!can) f.a = .45f; cv.text(k.x + w / 2, k.y + 30, MODE[m], 17, f, 1, .5f); if (focus == STAY0 + m) ring(k, 24); hit(k, STAY0 + m, can); }
				picker({col.x, y + h - pick, wr, pick}); }
		}
		float y = H0 - 28 - 44; if (n > 4) { key({x0 + (on ? 236 : 0), y, 214, 44}, CHANNEL, "Pick a channel yourself", sheet == SCHANNEL ? 2 : 0); }
		if (on) key({x0, y, 226, 44}, POWER, "Stop and give Wi-Fi back", 0);
		else { std::string v; { std::lock_guard<std::mutex> l(newer_m); v = newer; } cv.text(x0, y + 27, "Version " VERSION + (v.empty() ? "" : ". Version " + v + " is out: run git pull and install.sh"), 14, v.empty() ? T->soft : T->ink); }
		round(x0 + C - 44, y, FULL, IFULL); if (shared) cv.text(x0 + C - 60, y + 27, viewers ? "A phone is watching" : "Open to phones", 14, T->soft, 0, 1);
	}

	// ---- watching: the picture, and one bar that comes when the mouse moves
	float bx = 0, by = 0, bw = 0;                                       // where the bar is
	void bar(float W0, float H0) {
		bw = std::min(BARW, W0 - 24); bx = (W0 - bw) / 2; by = H0 - BARH - (H0 < 720 ? 18 : 28); cv.box({bx, by, bw, BARH}, OVER.bg, BARH / 2); hit({bx, by, bw, BARH}, -2, false);
		const float k = by + 10; float x = bx + 10; bool lock = st.lock; char b[24]; auto rule = [&](float v) { cv.box({v, by + 19, 1, 26}, rgb8(0xffffff, .22f)); };
		auto wide = [&](float v, float w, int id, bool lit) { Rect q{v, k, w, 44}; if (lit) cv.box(q, OVER.ink, 22); else if (hot == id) cv.box(q, HOT, 22); if (focus == id) ring(q, 22); hit(q, id); return lit ? OVER.on : OVER.ink; };
		if (cansearch) { round(x, k, BACK, IBACK); x += 46; }
		{ Col c = wide(x, 138, CHANNEL, sheet == SCHANNEL); int m = st.mhz; float w = cv.text(x + 16, k + 28.5f, name(m, band), 19, c, 1); if (w < 40) { Col s = c; s.a = .8f; cv.text(x + 25 + w, k + 28, std::to_string(m), 15, s); } icon(IDOWN, x + 119, k + 23, c, 17); x += 138 + 4; }
		rule(x); x += 5;
		{ Col c = wide(x, 112, SIGNAL, sheet == SSIGNAL); int n = !lock ? 0 : st.snr >= 28 ? 4 : st.snr >= 20 ? 3 : st.snr >= 13 ? 2 : 1; for (int i = 0; i < 4; i++) { Col q = i < n ? (sig.weak ? RED : c) : c; if (i >= n) q.a = .3f; cv.box({x + 14 + i * 6.f, k + 26 - i * 4.f, 4, 5 + i * 4.f}, q, 1); } if (lock) snprintf(b, sizeof b, "%.0f dB", (double)st.snr); cv.text(x + 46, k + 28, lock ? b : "No signal", lock ? 16 : 13, c); x += 112; }
		float e = bx + bw - 10; e -= 44; round(e, k, FULL, IFULL); e -= 46; round(e, k, PHONE, IPHONE, sheet == SPHONE); if (shared) cv.box({e + 32, k + 6, 8, 8}, viewers ? rgb8(0x58c47a) : OVER.soft, 4);
		if (rec.on) { int sec = now() - trec; snprintf(b, sizeof b, "%d:%02d", sec / 60, sec % 60); e -= 88; Rect q{e, k, 86, 44}; cv.box(q, rgb8(0xc92a20), 22); cv.box({e + 17, k + 16, 12, 12}, OVER.ink, 2); cv.text(e + 37, k + 28, b, 16, OVER.ink, 1); if (focus == RECORD) ring(q, 22); hit(q, RECORD); }
		else { e -= 46; Rect q{e, k, 44, 44}; if (hot == RECORD) cv.box(q, HOT, 22); cv.box({e + 13, k + 13, 18, 18}, RED, 9); if (focus == RECORD) ring(q, 22); hit(q, RECORD); }
		e -= 116; { Col c = wide(e, 112, PICTURE, sheet == SPICTURE); icon(ITUNE, e + 26, k + 22, c); cv.text(e + 43, k + 28, "Picture", 16, c); }
		float mw = 208, mx = (x + e - mw) / 2; cv.box({mx, k, mw, 44}, rgb8(0xffffff, .13f), 22); for (int m = 0; m < 2; m++) { Rect q{mx + 4 + m * 100, k + 4, 100, 36}; bool me = m == mode; if (me) cv.box(q, OVER.ink, 18); else if (hot == MODE0 + m) cv.box(q, HOT, 18); cv.text(q.x + 50, k + 28, MODE[m], 16, me ? OVER.on : OVER.ink, me, .5f); if (focus == MODE0 + m) ring(q, 18); hit(q, MODE0 + m); }
	}
	void nopicture(float W0, float H0) {                                // words in place of a picture
		std::string a, b; if (scan_pct >= 0) { a = "Searching"; b = "Listening on every channel for a transmitter."; } else if (!st.lock) { a = "No video on " + name(st.mhz, band); b = cansearch ? "Check that the transmitter is on, or press S to look for it on every channel." : "Waiting for a picture."; } else return;
		cv.box({0, 0, W0, H0}, rgb8(0x000000, .82f)); float x = std::max(40.f, W0 * .5f - 260), y = H0 * .42f; cv.text(x, y, a, 38, OVER.ink, 1); cv.wrap(x, y + 36, 440, b, 18, OVER.soft);
	}
	Rect pop(float x, float w, float h) { Rect q{std::clamp(x, 12.f, std::max(12.f, cvw - w - 12)), by - 12 - h, w, h}; if (page == HOME) { cv.box(q, rgb8(0x242529), 22); cv.box(q, rgb8(0xffffff, .2f), 22, 1); } else cv.box(q, OVER.bg, 22); hit(q, -2, false); sheetq = q; return q; }
	float cvw = 0, big = 1; Rect sheetq = {};                              // big: the start screen grows with the window
	void slider(float x, float y, float w, int id, const char *t) {       // its name and value above it
		bool can = canslide(id); float v = dialled(id), p = place(id, v), mid = id == BRIGHT ? .5f : 2 / 3.f; track[id - HOWSHARP] = {x, y, w, 0}; bool h = hot == id || drag == id; Col i = OVER.ink, s = OVER.soft; if (!can) i.a = s.a = .5f;
		char b[16]; if (id == BRIGHT) snprintf(b, sizeof b, "%+.0f", v * 100); else snprintf(b, sizeof b, "%.0f%%", v * 100); cv.text(x, y - 17, t, 15, i, 1); cv.text(x + w, y - 17, !can ? "in Spectate" : std::fabs(v) < .005f ? id == BRIGHT ? "0" : "off" : b, 14, s, 0, 1);
		cv.box({x, y - 2, w, 4}, rgb8(0xffffff, .25f), 2); if (!can) return;
		float a = id == BRIGHT ? std::min(p, mid) : 0, e = id == BRIGHT ? std::max(p, mid) : p; if (e > a) cv.box({x + a * w, y - 2, (e - a) * w, 4}, i, 2); cv.box({x + mid * w - 1, y - 7, 2, 14}, rgb8(0xffffff, .5f)); float k = h ? 10 : 9; cv.box({x + p * w - k, y - k, 2 * k, 2 * k}, i, k);
		Rect q{x - 10, y - 14, w + 20, 28}; if (focus == id) cv.box(q, i, 10, 2); hit(q, id);
	}
	// The looks, shown on the picture as it is now
	std::vector<uint32_t> shot; int shoth = 480, shots = 0; double tshot = 0;
	void shoot() { std::lock_guard<std::mutex> l(scr.m); shot.assign(scr.px.begin(), scr.px.begin() + W * scr.h); shoth = scr.h; shots++; tshot = now(); }
	void thumb(Rect q, int k) {                                           // the same sums as the shader in spectate.h, without its fine points
		float lo = 0, hi = 1; if (k > 1) { std::vector<float> v; for (size_t i = 0; i < shot.size(); i += 97) { uint32_t c = shot[i]; v.push_back((.299f * (c >> 16 & 255) + .587f * (c >> 8 & 255) + .114f * (c & 255)) / 255); } if (!v.empty()) { std::sort(v.begin(), v.end()); lo = std::min(v[v.size() / 100], .235f); hi = std::max(v[v.size() * 99 / 100], .59f); } }
		const float g = k == 3 ? std::exp2(-.35f * .9f) : 1; auto look = [=](float *c) {
			float l = .299f * c[0] + .587f * c[1] + .114f * c[2]; if (k == 4) c[0] = c[1] = c[2] = l;
			if (k > 1) { float m = std::clamp((l - .6f * lo) * std::clamp(.96f / std::max(hi - .6f * lo, .1f), 1.f, 1.3f), 0.f, 1.f), f = std::min(m / std::max(l, .02f), 1.4f); for (int i = 0; i < 3; i++) c[i] *= f; float l2 = l * f, s = std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]}), u = 1 + (.55f - .35f * std::clamp(s * 1.6f, 0.f, 1.f)) * std::clamp((s - .015f) / .05f, 0.f, 1.f); for (int i = 0; i < 3; i++) c[i] = std::clamp(l2 + (c[i] - l2) * u, 0.f, 1.f); }
			if (g != 1) for (int i = 0; i < 3; i++) c[i] = std::pow(c[i], g); };
		cv.image(q, shot.empty() ? nullptr : shot.data(), W, shoth, 12, k == 0, look);
	}
	void toggler(float &x, float y, int id, const char *t, bool on, float ms) {
		char b[16] = ""; if (ms >= .5f) snprintf(b, sizeof b, "+%.0f ms", ms); float a = cv.text(0, 0, t, 15, OVER.ink, 0, 0, false), c = *b ? cv.text(0, 0, b, 13, OVER.soft, 0, 0, false) + 6 : 0, w = 36 + 10 + a + c; Rect q{x - 8, y, w + 16, 40}; if (hot == id) cv.box(q, HOT, 12); if (focus == id) cv.box(q, OVER.ink, 12, 2);
		Rect s{x, y + 10, 36, 20}; cv.box(s, on ? OVER.ink : rgb8(0xffffff, .25f), 10); cv.box({on ? s.x + 19 : s.x + 3, s.y + 3, 14, 14}, on ? OVER.on : OVER.ink, 7); cv.text(x + 46, y + 25.5f, t, 15, OVER.ink); if (*b) cv.text(x + 52 + a, y + 25.5f, b, 13, OVER.soft); hit(q, id); x += w + 26;
	}
	void picture() {
		const float pad = 22, w = bw, in = w - 2 * pad, tw = (in - 48) / 5, th = tw * .66f, h = 50 + th + 34 + 62 + (more ? 58 : 0) + 6; Rect q = pop(bx, w, h); float x = q.x + pad, y = q.y; int me = which(), c = lround(cost());
		cv.text(x, y + 32, std::string("Picture in ") + MODE[mode], 17, OVER.ink, 1); cv.text(x + in, y + 32, !mode ? "adds no delay" : "about " + std::to_string(c) + " ms later than Low delay", 14, OVER.soft, 0, 1); y += 48;
		for (int k = 0; k < 5; k++) { Rect t{x + k * (tw + 12), y, tw, th}; int id = LOOK0 + k; thumb(t, k); if (k == me) cv.box({t.x - 3, t.y - 3, t.w + 6, t.h + 6}, OVER.ink, 15, 3); else if (hot == id) cv.box(t, OVER.ink, 12, 2); cv.text(t.x + 2, y + th + 22, LOOK[k], 14.5f, k == me ? OVER.ink : OVER.soft, k == me); if (focus == id) cv.box({t.x - 6, t.y - 6, t.w + 12, t.h + 36}, OVER.ink, 16, 2); hit({t.x, t.y, t.w, t.h + 28}, id); }
		y += th + 34 + 44; const float kw = 84, sw = (in - kw - 3 * 28) / 3; slider(x + 2, y, sw - 4, HOWSHARP, "Sharpness"); slider(x + sw + 28, y, sw, HOWVIVID, "Colour"); slider(x + 2 * (sw + 28), y, sw, BRIGHT, "Brightness"); key({x + in - kw, y - 32, kw, 42}, MORE, more ? "Less" : "More", 0, true, 15);
		if (!more) return;
		y += 24; cv.box({x, y, in, 1}, rgb8(0xffffff, .16f)); y += 11; const char *n[3] = {"Off", "Simple", "AI"}; const float wd[3] = {44, 66, 40}; float a = x; cv.text(a, y + 25.5f, "Noise", 15, OVER.ink); a += 50; int cnt = 2 + mode; cv.box({a, y + 2, mode ? 156.f : 116.f, 36}, rgb8(0xffffff, .13f), 18); a += 3;
		for (int k = 0; k < cnt; k++) { Rect s{a, y + 5, wd[k], 30}; bool on = k == (opt.noise == 2 && spec.tried && spec.which < 0 ? 1 : opt.noise); int id = NOISE0 + k; if (on) cv.box(s, OVER.ink, 15); else if (hot == id) cv.box(s, HOT, 15); cv.text(s.x + s.w / 2, y + 25, n[k], 14, on ? OVER.on : OVER.ink, on, .5f); if (focus == id) ring(s, 15); hit(s, id); a += wd[k]; } a += 24;
		if (mode) { toggler(a, y, SYNC, "No tearing", opt.sync, cost(SYNC)); toggler(a, y, MOTION, "Smooth", opt.smooth, cost(MOTION)); }
		float e = x + in; auto small = [&](const char *t, int id, float v, int how) { e -= v; key({e, y + 1, v, 38}, id, t, how, true, 14); e -= 8; }; small("Reset", RESET, 64, 0); small("Save", PHOTO, 60, 0); if (mode) small("Compare", SPLIT, 86, split ? 2 : 0);
	}
	void phone() {
		const float w = 312, in = w - 44; if (!shared) { Rect q = pop(bx + bw - w, w, 150); cv.text(q.x + 22, q.y + 34, "Watch on your phone", 18, OVER.ink, 1); cv.wrap(q.x + 22, q.y + 62, in, "This computer isn’t connected to your home network. Plug in a network cable, then open this again.", 15, OVER.soft); return; }
		std::string url = "http://" + ip + ":" + std::to_string(port); auto m = qr(url); float side = H_ < 720 ? 220 : 268, k = std::floor((side - 44) / 25 * cv.s) / cv.s, o = (side - 25 * k) / 2; Rect q = pop(bx + bw - w, w, side + 234); float x = q.x + 22, y = cv.wrap(x, q.y + 62, in, "Scan with a phone that’s on the same Wi-Fi network.", 15, OVER.soft) + 16; cv.text(x, q.y + 34, "Watch on your phone", 18, OVER.ink, 1);
		cv.box({x + (in - side) / 2, y, side, side}, rgb8(0xffffff), 12); for (size_t j = 0; j < m.size(); j++) for (size_t i = 0; i < m.size(); i++) if (m[j][i]) cv.box({x + (in - side) / 2 + o + i * k, y + o + j * k, k, k}, rgb8(0x111113));
		y += side + 26; cv.text(x, y, url.substr(7), 17, OVER.ink, 1); y = cv.wrap(x, y + 22, in, "Anyone on your network can watch and change channel while this is on.", 13, OVER.soft); key({x, y + 14, 100, 38}, UNSHARE, "Turn off", 0, true, 14);
	}
	float H_ = 0;
	void channels(float x, float bottom) {                               // all forty, with how strongly the last search heard each
		const float cw = 47, ch = 44, g = 4, w = 44 + 26 + 8 * cw + 7 * g, h = 66 + 5 * (ch + g) + 14; float was = by; by = bottom; Rect q = pop(x, w, h); by = was; float X = q.x + 22, y = q.y + 34; int cur = want_mhz; cv.text(X, y, "Channel", 18, OVER.ink, 1);
		int over = cur; bool on_ = hot >= GRID && hot < GRID + 40; if (on_) over = BANDS[(hot - GRID) / 8].mhz[(hot - GRID) % 8]; cv.text(X + w - 44, y, name(over, on_ ? (hot - GRID) / 8 : band) + ", " + std::to_string(over) + " MHz", 14, OVER.soft, 0, 1); y += 22;
		float top = -200, low = 200; for (auto &p : scan_pow) if (p > -190) { top = std::max<float>(top, p); low = std::min<float>(low, p); }
		for (int b = 0; b < 5; b++, y += ch + g) { cv.text(X, y + 28, BANDS[b].name, 17, OVER.soft, 1); for (int k = 0; k < 8; k++) {
			int m = BANDS[b].mhz[k], id = GRID + b * 8 + k, near = 0; bool me = m == cur; Rect c{X + 26 + k * (cw + g), y, cw, ch}; cv.box(c, me ? OVER.ink : hot == id ? rgb8(0x55555b) : OVER.tile, 10); cv.text(c.x + cw / 2, y + (top > -190 ? 24 : 28), std::to_string(k + 1), 17, me ? OVER.on : OVER.ink, 1, .5f);
			for (int i = 1; i < NSCAN; i++) if (std::abs(SCANCH[i] - m) < std::abs(SCANCH[near] - m)) near = i;
			if (top > -190 && scan_pow[near] > -190) { float v = std::clamp((scan_pow[near] - low) / std::max(25.f, top - low), 0.f, 1.f); Col l = me ? OVER.on : OVER.ink; l.a = .85f; if (v > .08f) cv.box({c.x + 9, y + ch - 10, (cw - 18) * v, 3}, l, 1.5f); }
			if (focus == id) ring(c, 10);
			hit(c, id); } }
	}
	void signal() {
		const float w = 312, g = 268, meas = res.empty() ? 62 : 46 + 24.f * res.size(), ant = nant == 2 && st.lock ? 46 : 0, h = 176 + ant + 34 + meas + 60; Rect q = pop(bx + 170, w, h); float x = q.x + 22, top = q.y + 52; const float gh = 72; const Col soft = OVER.soft, TEXT = OVER.ink; char b[96]; cv.text(x, q.y + 34, "Signal", 18, TEXT, 1);
		for (int d = 0; d <= 50; d += 25) { float y = top + gh - d / 50.f * gh; cv.box({x, y - .5f, g - 24, 1}, rgb8(0xffffff, .22f)); cv.text(x + g, y + 4, std::to_string(d), 12, soft, 0, 1); }
		float step = (g - 24) / 120, x0 = x + g - 24 - (sig.h.empty() ? 0 : sig.h.size() - 1) * step;
		for (size_t k = 0; k < sig.h.size(); k++) {
			float v = sig.h[k], X = x0 + k * step; if (v < 0) { cv.box({X - step / 2, top + gh - 5, step, 5}, RED); continue; }   // red: no picture
			auto Y = [&](float s) { return top + gh - std::clamp(s, 0.f, 50.f) / 50 * gh; }; float y = Y(v), p = k && sig.h[k - 1] >= 0 ? Y(sig.h[k - 1]) : y;
			cv.box({X - step, std::min(y, p) - 1, step + .5f, std::fabs(y - p) + 2}, TEXT);
		}
		float y = top + gh + 26; if (sig.h.empty()) cv.text(x, y, "Waiting for a picture", 15, soft);
		else { if (sig.low < 99) { snprintf(b, sizeof b, "Lowest %.0f dB", sig.low); cv.text(x, y, b, 15, TEXT, 1); } cv.text(x + 114, y, !sig.lost ? "never lost" : sig.lost == 1 ? "lost once" : "lost " + std::to_string(sig.lost) + " times", 14, soft); Rect c{x + g - 72, y - 18, 78, 26}; if (hot == RESETSIG) cv.box(c, HOT, 13); if (focus == RESETSIG) cv.box(c, TEXT, 13, 2); cv.text(x + g, y, "Start over", 14, TEXT, 0, 1); hit(c, RESETSIG); }
		y = q.y + 176; if (ant) { float a = st.ant * g; cv.box({x, y, std::max(0.f, a - 1), 8}, TEXT, 2); cv.box({x + a + 1, y, std::max(0.f, g - a - 1), 8}, rgb8(0xffffff, .35f), 2); cv.text(x, y + 25, "Antenna 1", 13, soft); cv.text(x + g, y + 25, "Antenna 2", 13, soft, 0, 1); y += ant; }
		y += 18; cv.text(x, y, "Delay", 17, TEXT, 1); cv.text(x + g, y, "camera to screen", 13, soft, 0, 1);
		if (res.empty()) cv.wrap(x, y + 22, g, lat_n ? "Hold the drone’s camera up to this window. It flashes: 12 seconds for what is on now, a minute for all settings." : "The flashes didn’t show in the picture. Move the camera closer.", 14, soft);
		else { double most = 1; for (auto &r : res) most = std::max(most, r.ms); float v = y + 10;
			for (auto &r : res) { cv.box({x, v, float(g * r.ms / most), 21}, rgb8(0xffffff, .16f), 4); if (r.own * g / most > 3) cv.box({x, v, float(g * std::min(r.own, r.ms) / most), 21}, rgb8(0x2f5cf0), 4); std::string nm = r.name; while (nm.size() > 9 && cv.text(0, 0, nm, 13, TEXT, 0, 0, false) > g - 64) nm = nm.substr(0, nm.size() - (nm.size() > 3 && nm.substr(nm.size() - 3) == "…" ? 4 : 1)) + "…"; cv.text(x + 8, v + 15.5f, nm, 13, TEXT); snprintf(b, sizeof b, "%.0f ms", r.ms); cv.text(x + g - 6, v + 15.5f, b, 14, TEXT, 1, 1); v += 24; }
			cv.box({x, v + 5, 10, 10}, rgb8(0x2f5cf0), 2); cv.text(x + 16, v + 14.5f, "this program", 13, soft); cv.box({x + 112, v + 5, 10, 10}, rgb8(0xffffff, .3f), 2); cv.text(x + 128, v + 14.5f, "camera, radio, monitor", 12.5f, soft); }
		y = q.y + h - 58; key({x, y, 116, 38}, MEASURE, lat_n >= 0 ? "Measure again" : "Measure", 1, true, 14); key({x + 124, y, 144, 38}, COMPARE, "Compare settings", 0, true, 14);
	}
	// what a control does and its key, shown when the mouse rests on it
	std::pair<std::string, const char *> tip(int id) const {
		switch (id) {
			case MODE0: return {"For flying: the least delay", "V"}; case MODE1: return {"For watching: the best picture", "V"}; case PICTURE: return {"Change how the picture looks", "O"}; case BACK: return {"Who else is on air", "H"}; case CHANNEL: return {"Another channel", "← →"};
			case RECORD: return {rec.on ? "Stop recording" : "Record to Videos/FPV", "R"}; case SIGNAL: return {"Signal quality and delay", "T"}; case PHONE: return {"Watch on a phone", "P"}; case FULL: return {full ? "Leave full screen" : "Full screen, or double-click", "F"};
			case NOISE0: case NOISE1: case NOISE2: return {"Noise reduction", "N"}; case HOWSHARP: return {"On or off", "E"}; case HOWVIVID: return {"On or off", "B"}; case SYNC: return {"Waits for the monitor, so a picture is never shown half and half", "Y"}; case MOTION: return {hz_ < 63 ? "Needs a monitor faster than 60 Hz" : "Adds pictures in between", "M"};
			case SPLIT: return {"Left half: the picture as received", "X"}; case PHOTO: return {"Saves the picture to Videos/FPV", "I"}; case RESET: return {"Back to how it was at first", ""}; case MEASURE: return {"Measures what is on now", "L"}; }
		return {"", nullptr};
	}
	float hz_ = 60;
	int resting = -1; double trest = 0;                                 // the control the mouse has been resting on
	void drawtip(float W0) {
		auto [t, k] = tip(resting); if (!k || page == HOME) return;
		auto h = std::find_if(hits.begin(), hits.end(), [&](Hit &q) { return q.id == resting; }); if (h == hits.end()) return;
		bool has = *k; float a = cv.text(0, 0, t, 14, OVER.ink, 0, 0, false), b = has ? cv.text(0, 0, k, 13, OVER.ink, 1, 0, false) + 14 : 0, w = a + b + (has ? 34 : 24), x = std::clamp(h->q.x + h->q.w / 2 - w / 2, 8.f, W0 - w - 8), y = h->q.y - 44;
		cv.box({x, y, w, 34}, rgb8(0x111113), 10); cv.box({x, y, w, 34}, rgb8(0xffffff, .25f), 10, 1); cv.text(x + 12, y + 22, t, 14, OVER.ink); if (has) { cv.box({x + a + 22, y + 7, b, 20}, OVER.tile, 5); cv.text(x + a + 22 + b / 2, y + 21.5f, k, 13, OVER.ink, 1, .5f); }
	}
	std::string signature(int w, int h, bool bar) {
		char b[640]; auto s = rx.state.load(); bool on = s == Receiver::ON, live = bar && page == WATCH && on; const Set &q = sets[mode];
		snprintf(b, sizeof b, "%d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %.3f %.3f %.3f %d ", w, h, bar, (int)s, page, band, (int)st.mhz, (int)want_mhz, hot, focus, sheet, shared, (int)(viewers > 0), full, wifi, on ? (int)st.lock : 0, live ? (int)lround(st.snr) : 0, live && sheet == SSIGNAL ? (int)lround(st.ant * 20) : 0, rec.on ? (bar ? int(now() - trec) : 1) : -1, (int)scan_pct, mode * 1000 + opt.whole * 128 + opt.sync * 64 + opt.smooth * 32 + opt.vivid * 16 + opt.sharp * 8 + opt.noise * 2 + ai_on, q.sharp, q.vivid, q.bright, q.colour);
		std::string pw; if (page == HOME) pw += std::to_string(onair.ver);
		if (sheet == SSIGNAL) { char c[96]; snprintf(c, sizeof c, " %f %d %d %d %d", sig.next, lat_n, (int)sig.h.size(), sig.lost, (int)res.size()); pw += c; }
		if (sheet == SPICTURE) { char c[96]; snprintf(c, sizeof c, " %d %.0f %d %d %d", spec.which, cost(), drag, more, shots); pw += c; }
		pw += " " + std::to_string(resting * 2 + split) + (sig.weak ? "w" : ""); { std::lock_guard<std::mutex> l(newer_m); pw += newer; }
		return b + pw + (now() < ttoast ? toast : "") + rx.err();
	}
	int run(const std::string &file, const std::string &dir, const std::string &helper, int prt, bool autostart) {
		port = prt; rx.file = file; rx.helper = helper; if (!cv.load(dir)) return 1;
		const char *xc = getenv("XDG_CONFIG_HOME"); std::string cd = xc && *xc ? xc : std::string(getenv("HOME") ? getenv("HOME") : "/tmp") + "/.config"; mkdir(cd.c_str(), 0700); conf = cd + "/wifi-fpv";
		dir_ = dir; bool plain = !denoise, mono = !colour; restore(); if (want_nice) mode = 1; if (plain) set().o.noise = 0; if (mono) set().colour = false; st.mhz = (int)want_mhz; aband(want_mhz); cansearch = file.empty() && play.empty() && !echo_ms; desk = darkdesk() ? &DARK : &LIGHT;
		SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear"); SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1"); setenv("SDL_VIDEO_X11_WMCLASS", "wifi-fpv", 1); SDL_SetHint(SDL_HINT_APP_NAME, "Wi-Fi FPV"); SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
		if (SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "window: %s\n", SDL_GetError()); return 1; }
		int w0 = 1080, h0 = 810; SDL_Rect u; if (!SDL_GetDisplayUsableBounds(0, &u) && u.h < h0 + 40) { h0 = std::max(672, u.h - 60); w0 = std::max(960, h0 * 4 / 3); }
		win = SDL_CreateWindow("Wi-Fi FPV", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w0, h0, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
		if (win) SDL_SetWindowMinimumSize(win, 960, 672);
		SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengl");                                  // Spectate draws with it; SDL takes another if it is missing
		r = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED) : nullptr; if (win && !r) r = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);   // no vsync: less delay
		if (!r) { fprintf(stderr, "window: %s\n", SDL_GetError()); return 1; }
		if (!spec.init(r)) fprintf(stderr, "No OpenGL shaders: using plain drawing\n"); else spec.start(); apply();
		SDL_Cursor *hand = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_HAND), *arrow = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
		if (updates && file.empty()) check_update();
		if (file.empty() && !getenv("WIFI_FPV_AIR")) nocard = missing_card();
		wifi = online_by_wifi(); if (autostart && nocard.empty()) { after = 2; rx.start(); }
		std::string drawn; uint64_t seen = 0; std::vector<uint32_t> px; double tnext = 0, tdraw = 0, flip = 0, tend = 0; bool white = false, wasrec = false, closing = false; int ow = 0, oh = 0, oy0 = 1 << 30, oy1 = 0; bool dirty = true; float level[30] = {}; double levelt[30] = {};
		for (;;) {
			SDL_Event e; double t = now();
			while (SDL_PollEvent(&e)) {
				if (e.type == SDL_QUIT) closing = true;
				if (e.type == SDL_MOUSEMOTION) { e.motion.x /= big; e.motion.y /= big; }
				if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) { e.button.x /= big; e.button.y /= big; }
				if (e.type == SDL_WINDOWEVENT || e.type == SDL_RENDER_TARGETS_RESET) dirty = true;
				if (e.type == SDL_RENDER_DEVICE_RESET) { spec.lost(); spec.init(r); apply(); }
				auto at = [&](int mx, int my) { for (size_t k = hits.size(); k--;) if (hits[k].q.has(mx, my)) return hits[k].on ? hits[k].id : -1; return -1; };
				if (!jobs.empty() && ((e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE) || e.type == SDL_MOUSEBUTTONDOWN)) { cancel = true; continue; }
				if (!jobs.empty() && (e.type == SDL_KEYDOWN || e.type == SDL_MOUSEBUTTONUP)) continue;
				if (e.type == SDL_MOUSEMOTION) { if (drag > 0) { auto &q = track[drag - HOWSHARP]; slide(drag, (e.motion.x - q.x) / q.w); moved = t; continue; } int was = hot; hot = at(e.motion.x, e.motion.y); if (hot != was) { trest = t; resting = -1; } moved = std::max(moved, t); SDL_SetCursor(hot > 0 ? hand : arrow); }
				if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_LEAVE) hot = resting = -1;
				if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
					focus = -1; moved = std::max(moved, t); int id = at(e.button.x, e.button.y); bool blank = std::none_of(hits.begin(), hits.end(), [&](Hit &h) { return h.q.has(e.button.x, e.button.y); }); press = id; trest = 1e18; resting = -1;
					if (id >= HOWSHARP && id <= BRIGHT) { drag = id; auto &q = track[id - HOWSHARP]; slide(id, (e.button.x - q.x) / q.w); }
					if (sheet && (blank || (page == HOME && id != CHANNEL && (id < GRID || id >= GRID + 40) && !sheetq.has(e.button.x, e.button.y)))) { sheet = 0; press = -1; } else if (blank && page == WATCH && e.button.clicks == 2) act(FULL);
				}
				// Act on release: while the button is down the desktop can't open its password dialog
				if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT && drag > 0) { drag = press = -1; save(); hot = at(e.button.x, e.button.y); }
				if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT) { int id = at(e.button.x, e.button.y); if (id > 0 && id == press) act(id); press = -1; }
				if (e.type != SDL_KEYDOWN) continue;
				auto k = e.key.keysym.sym; bool on = rx.state == Receiver::ON, see = page == WATCH, side = k == SDLK_LEFT || k == SDLK_RIGHT;
				if (side && focus >= HOWSHARP && focus <= BRIGHT) { slide(focus, place(focus, dialled(focus)) + (k == SDLK_RIGHT ? .04f : -.04f)); save(); continue; }
				if (e.key.repeat) continue;
				if (k == SDLK_TAB || (side && !see)) { std::vector<int> v; for (auto &h : hits) if (h.on) v.push_back(h.id); moved = std::max(moved, t); if (!v.empty()) { auto i = std::find(v.begin(), v.end(), focus); int d = k == SDLK_LEFT || e.key.keysym.mod & KMOD_SHIFT ? -1 : 1, n = v.size(); focus = i == v.end() ? v[d > 0 ? 0 : n - 1] : v[(i - v.begin() + d + n) % n]; } }
				else if ((k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE) && focus > 0) act(focus);
				else if (k == SDLK_RETURN && !see) { bool any; { std::lock_guard<std::mutex> g(onair.m); any = !onair.list.empty(); } act(on && any ? CARD : FIND); }
				else if (k == SDLK_ESCAPE) { if (sheet) sheet = 0; else if (focus > 0) focus = -1; else if (full) act(FULL); }
				else if (k == SDLK_q && (e.key.keysym.mod & KMOD_CTRL)) closing = true;
				else if (k == SDLK_f || k == SDLK_F11) act(FULL); else if (k == SDLK_s) act(FIND); else if (k == SDLK_v) choose(!mode);
				else if (!see) { if (k >= SDLK_1 && k <= SDLK_8 && on) act(CARD + 3 * (k - SDLK_1)); }                  // the rest is about the picture
				else if (k == SDLK_h) act(BACK); else if (k == SDLK_r) act(RECORD); else if (k == SDLK_p) act(PHONE); else if (k == SDLK_t) act(SIGNAL); else if (k == SDLK_i) act(PHOTO); else if (k == SDLK_o) act(PICTURE);
				else if (!play.empty() && side) want_seek = k == SDLK_RIGHT ? 10 : -10;
				else if (k == SDLK_x) act(SPLIT); else if (k == SDLK_l) act(MEASURE);
				else if (side && scan_pct < 0) {                                              // next channel up or down in this band
					int cur = want_mhz, best = 0; for (int m : BANDS[band].mhz) if (k == SDLK_RIGHT ? m > cur && (!best || m < best) : m < cur && m > best) best = m; if (best) { tune(best); say(name(best, band) + ", " + std::to_string(best) + " MHz"); } }
				else if (k >= SDLK_1 && k <= SDLK_5) { act(LOOK0 + k - SDLK_1); say(LOOK[k - SDLK_1]); }
				else if (int id = k == SDLK_n ? NOISE : k == SDLK_c ? COLOUR : k == SDLK_y ? SYNC : k == SDLK_m ? MOTION : k == SDLK_b ? VIVID : k == SDLK_e ? SHARP : 0) { if (spec.ok || id == SYNC || id == NOISE || id == COLOUR) toggle(id); }
			}
			if (!jobs.empty() && !lat.on) { apply(jobs[job].o); t = now(); std::lock_guard<std::mutex> l(lat.m); lat.flips.clear(); lat.s.clear(); lat.on = true; white = false; flip = t + 1; tend = t + (jobs.size() > 1 ? 10 : 13); part = 0; parts = 0; std::fill(level, level + 30, -1e3f); }
			if (rx.state == Receiver::ON) { if (after == 1) act(FIND); else if (after == 2) { page = WATCH; moved = t + 2; } after = 0; sample(t); } else if (rx.state == Receiver::OFF) after = 0;
			if (page == HOME && t - tkeep > .5) { tkeep = t; keep(); }                    // the card of the channel that is on stays alive
			if (sheet == SPICTURE && t - tshot > 3 && drag < 0) shoot();
			if (hot > 0 && drag < 0 && resting != hot && t - trest > .6) resting = hot;
			if (quit) closing = true;
			if (closing) { if (rx.state == Receiver::ON) { if (shared) share(false); rx.stop(); } if (rx.state == Receiver::OFF) break; }
			if (rx.ended && rx.state == Receiver::ON) { if (shared) share(false); rx.stop(); }
			if (rx.state != Receiver::ON && (page == WATCH || shared)) { page = HOME; sheet = 0; if (shared) { lan_close(); shared = false; } }
			if (spec.behind > 400) { spec.behind = 0; if (ai_on && ai_size == "auto") { spec.which = -1; apply(); say("AI is off: this computer is too slow for it"); } }   // about ten times in a few seconds
			if (rec.on && !wasrec) trec = t;
			if (wasrec != rec.on) { wasrec = rec.on; std::lock_guard<std::mutex> l(rec.m); say(rec.msg); }
			else if (!rec.on) { std::lock_guard<std::mutex> l(rec.m); if (!rec.msg.empty() && rec.fresh) say(rec.msg); rec.fresh = false; }
			if (finding && scan_pct < 0 && !want_scan) { finding = false; if (scan_found) { aband(scan_found); save(); } }
			int rw, rh, ww, wh; SDL_GetRendererOutputSize(r, &rw, &rh); SDL_GetWindowSize(win, &ww, &wh); float sc = float(rw) / std::max(1, ww);
			bool turn = lat.on && t > flip;                                              // the delay meter: black or white, about 1.4 flashes a second (more than 3 could harm people with epilepsy)
			if (turn) { white = !white; flip = t + .3 + .1 * (rand() / (double)RAND_MAX); dirty = true; }
			if (lat.on && (t > tend || cancel || closing || rx.state != Receiver::ON)) {
				lat.on = false; std::lock_guard<std::mutex> l(lat.m); auto [ms, n] = latency(lat.flips, lat.s); sig = {}; bool stop = cancel || closing || rx.state != Receiver::ON; char b[160] = "Measuring stopped"; std::string name = jobs[job].name; bool many = jobs.size() > 1;
				if (!stop) { lat_n = n; if (n) { snprintf(b, sizeof b, "%s: %.0f ms from camera to screen, %.0f ms at best", name.c_str(), ms, lat_min); auto i = std::find_if(res.begin(), res.end(), [&](Res &q) { return q.name == name; }); Res q{name, ms, lat_min, n, parts ? part / parts * 1e3 : 0}; char c[60]; if (opt.whole) snprintf(c, sizeof c, "reserve %.1f ms", spec.lag * 1e3); else snprintf(c, sizeof c, "from dark to bright in %.0f ms", lat_rise); printf("%s: this program %.1f ms of it, %s; %d flashes, monitor %d at %.0f Hz%s, %.0f dB\n", name.c_str(), q.own, c, n, SDL_GetWindowDisplayIndex(win), hz(), full ? ", full screen" : "", (double)st.snr); if (i == res.end()) res.push_back(q); else *i = q; } else { snprintf(b, sizeof b, "Couldn’t measure. Point the camera at this window from close up."); if (!job) stop = true; } }
				puts(b); fflush(stdout); if (stop || ++job >= jobs.size()) { jobs.clear(); job = 0; cancel = false; apply(); say(stop || !many ? b : "Done. The delays are under Signal"); ttoast = now() + 12; if (many && !stop) sheet = SSIGNAL; } dirty = true; continue;
			}
			bool on = rx.state == Receiver::ON, see = page == WATCH && on, fresh = false, nice = see && opt.whole && spec.ok, between = nice && opt.smooth && hz() > 63, tint = see && (opt.vivid || std::fabs(brightness) > .005f) && spec.ok && !nice, got = false; int h = vh ? vh : 480; double born = 0;
			if (!see) SDL_Delay(8);
			else {
				if (nice && !between) got = spec.wait(dirty ? 0 : lat.on ? std::clamp(int((flip - now()) * 1e3) + 1, 0, 12) : 12);                       // nothing to draw before the next picture is ready
				std::unique_lock<std::mutex> l(scr.m); if (!nice) scr.c.wait_for(l, std::chrono::milliseconds(20), [&] { return scr.draw != seen; });
				fresh = scr.draw != seen; seen = scr.draw; h = scr.h; born = scr.t; if (fresh && !nice) { auto &p = scr.held ? scr.whole : scr.px; px.assign(p.begin(), p.begin() + W * h); }
			}
			if (h != vh || !vid) { if (vid) SDL_DestroyTexture(vid); vid = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, W, h); vh = h; fresh = true; px.resize(W * h, 0xff000000u); }
			if (fresh && !nice && !tint) SDL_UpdateTexture(vid, nullptr, px.data(), W * 4);
			t = now(); bool bar_ = see && (t - moved < 2.5 || sheet || !st.lock || drag > 0 || focus > 0 || hot > 0); SDL_ShowCursor(!see || bar_); if (see && !bar_) resting = -1;
			SDL_Rect d; { int dw = std::min(rw, rh * 4 / 3), dh = dw * 3 / 4; d = {(rw - dw) / 2, (rh - dh) / 2, dw, dh}; }
			if (t - tdraw > .03) {
				hz_ = hz(); std::string n = signature(rw, rh, bar_);
				if (n != drawn) {
					drawn = n; tdraw = t; big = see ? 1 : std::clamp(std::min(ww / 1180.f, wh / 860.f), 1.f, 2.f); float U = ww / big, V = wh / big; cv.begin(rw, rh, sc * big); hits.clear(); cvw = U; H_ = V; sheetq = {}; T = see ? &OVER : desk;
					if (!see) { start(U, V); if (sheet == SCHANNEL) { T = &OVER; channels((U - 446) / 2, V - 84); } }
					else {
						nopicture(ww, wh); float dx = d.x / sc, dy = d.y / sc, dw = d.w / sc, dh = d.h / sc;
						if (st.lock && sig.weak) { cv.box({20, 20, 122, 36}, rgb8(0xc92a20), 18); cv.text(81, 43.5f, "Weak signal", 15, OVER.ink, 1, .5f); }
						if (rec.on && !bar_) { cv.box({ww - 84.f, 20, 64, 30}, rgb8(0x111113, .7f), 15); cv.box({ww - 72.f, 29, 12, 12}, RED, 6); cv.text(ww - 54, 40, "REC", 13, OVER.ink, 1); }
						if (split && nice && st.lock) {                            // which half is which
							float x = dx + dw / 2; cv.box({x - 1, dy, 2, dh}, OVER.ink);
							for (int k = 0; k < 2; k++) { const char *n = k ? "Now" : "As received"; float w = cv.text(0, 0, n, 15, OVER.ink, 1, 0, false) + 24, a = k ? x + 12 : x - 12 - w; cv.box({a, dy + 16, w, 32}, rgb8(0x111113, .85f), 16); cv.text(a + 12, dy + 37.5f, n, 15, OVER.ink, 1); } }
						if (bar_) { bar(ww, wh); if (sheet == SPHONE) phone(); else if (sheet == SSIGNAL) signal(); else if (sheet == SPICTURE) picture(); else if (sheet == SCHANNEL) channels(bx, by - 12); }
					}
					if (t < ttoast && !toast.empty()) { float tw = std::min(cv.text(0, 0, toast, 16, OVER.ink, 0, 0, false), U - 80), y = see ? (split && nice ? 62 : 20) : V - 74; cv.box({(U - tw) / 2 - 20, y, tw + 40, 42}, rgb8(see ? 0x111113 : 0x343438, see ? .9f : 1), 21); cv.text(U / 2, y + 26.5f, toast, 16, OVER.ink, 0, .5f); }
					if (resting > 0) drawtip(U);
					int from = std::min(cv.y0, oy0), to = std::max(cv.y1, oy1); if (ow != rw || oh != rh || !ovl) { from = 0; to = rh; if (ovl) SDL_DestroyTexture(ovl); ovl = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, rw, rh); SDL_SetTextureBlendMode(ovl, SDL_BLENDMODE_BLEND); ow = rw; oh = rh; }
					if (to > from) { cv.pixels(buf, from, to); SDL_Rect q{0, from, rw, to - from}; SDL_UpdateTexture(ovl, &q, buf.data() + size_t(from) * rw, rw * 4); }
					oy0 = cv.y0; oy1 = cv.y1; dirty = true;
				}
			}
			if (!(dirty || (nice ? between || got : fresh))) continue;
			if (between && !synced) { double d = tnext - now(); if (d > 0) SDL_Delay(d * 1e3); tnext = std::max(now(), tnext + 1 / hz()); }   // no vsync here: keep time ourselves
			dirty = false; SDL_SetRenderDrawColor(r, 0, 0, 0, 255); SDL_RenderClear(r); bool drew = nice && spec.draw(r, d, rh, hz());
			if (see && !drew) { if (tint) spec.plain(r, d, rh, px.data(), h, fresh); else SDL_RenderCopy(r, vid, nullptr, &d); }
			if (lat.on) {                                                               // read the picture back, then cover it with the flash
				float y[30]; if (drew) spec.levels(d, rh, y); else for (int k = 0; k < 30; k++) { long s = 0; int n = 0; for (int j = k * h / 30; j < (k + 1) * h / 30; j += 4) for (int x = W / 4; x < W * 3 / 4; x += 4) { s += Spectate::luma(px[j * W + x]); n++; } y[k] = float(s) / n; }
				SDL_SetRenderDrawColor(r, white * 255, white * 255, white * 255, 255); SDL_RenderClear(r); present(); double s = now(); std::lock_guard<std::mutex> l(lat.m); if (turn) lat.flips.push_back(s);
				if (drew ? spec.top != lasttop : fresh && !nice) { lasttop = spec.top; part += drew ? s - spec.top_t + h / 480. * 120 * 63.56e-6 : s - born; parts++; }   // whole pictures: a line waits half a field on average
				for (int k = 0; k < 30; k++) if (std::fabs(y[k] - level[k]) > .5f || s - levelt[k] > .01) { lat.s.push_back({s, k, y[k]}); level[k] = y[k]; levelt[k] = s; }
				continue;
			}
			if (ovl) SDL_RenderCopy(r, ovl, nullptr, nullptr);
			present();
			if (fresh && see && !nice && st.lock) swms = swms + .01 * ((now() - born) * 1e3 - swms);   // from samples to the graphics card
		}
		rx.wait(); SDL_Quit(); return 0;
	}
};
