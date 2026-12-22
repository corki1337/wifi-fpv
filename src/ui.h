// SPDX-License-Identifier: MIT
// The window: live picture on top, a tuning dial and one row of controls below it.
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

struct Col { float r, g, b, a = 1; };
static constexpr Col rgb8(unsigned h, float a = 1) { return {float(h >> 16 & 255), float(h >> 8 & 255), float(h & 255), a}; }
static constexpr Col CHASSIS = rgb8(0x2a2c29), NIGHT = rgb8(0x151614), PAPER = rgb8(0xe9e4d5), INK = rgb8(0x24251f), RED = rgb8(0xd13a22), TEXT = rgb8(0xece8dc), DIM = rgb8(0xa9a79c), KEY = rgb8(0x3b3e39), KEYHOT = rgb8(0x4b4f48);

struct Rect { float x, y, w, h; bool has(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; } };

struct Canvas {
	int w = 0, h = 0; float s = 1; std::vector<float> px;           // premultiplied
	std::vector<uint8_t> ttf[2]; stbtt_fontinfo font[2];
	struct Glyph { int w, h, x, y; float adv; std::vector<uint8_t> a; }; std::map<std::tuple<int, int, int>, Glyph> cache;

	bool load(const std::string &dir) {
		const char *n[2] = {"BarlowSemiCondensed-Medium.ttf", "BarlowSemiCondensed-SemiBold.ttf"};
		for (int k = 0; k < 2; k++) {
			std::ifstream f(dir + "/fonts/" + n[k], std::ios::binary); ttf[k].assign(std::istreambuf_iterator<char>(f), {});
			if (ttf[k].empty() || !stbtt_InitFont(&font[k], ttf[k].data(), 0)) { fprintf(stderr, "missing font %s/fonts/%s\n", dir.c_str(), n[k]); return false; }
		}
		return true;
	}
	void begin(int ww, int hh, float scale) { w = ww; h = hh; s = scale; px.assign(size_t(w) * h * 4, 0.f); }
	void put(int x, int y, const Col &c, float cov) {
		if (x < 0 || y < 0 || x >= w || y >= h || cov <= 0) return;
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
	float wrap(float x, float y, float width, const std::string &t, float size, Col c, float align = 0) {   // returns the last baseline
		std::string line; size_t i = 0;
		while (i <= t.size()) {
			size_t e = std::min(t.find(' ', i), t.size()); std::string word = t.substr(i, e - i), tryl = line.empty() ? word : line + " " + word;
			if (!line.empty() && text(0, 0, tryl, size, c, 0, 0, false) > width) { text(x, y, line, size, c, 0, align); y += size * 1.4f; line = word; } else line = tryl;
			i = e + 1;
		}
		text(x, y, line, size, c, 0, align); return y;
	}
	void pixels(std::vector<uint32_t> &o) const {
		o.resize(size_t(w) * h);
		for (size_t k = 0; k < o.size(); k++) { const float *p = &px[k * 4]; float a = p[3], n = a > 0 ? 1 / a : 0; o[k] = uint32_t(a * 255 + .5f) << 24 | uint32_t(std::min(255.f, p[0] * n) + .5f) << 16 | uint32_t(std::min(255.f, p[1] * n) + .5f) << 8 | uint32_t(std::min(255.f, p[2] * n) + .5f); }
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
		state = STARTING; fail(""); if (job.joinable()) job.join();
		job = std::thread([this] {
			external = !file.empty() || !access("/dev/mt7921_sdr", R_OK);
			if (!external && !elevate()) { release(); state = OFF; return; }
			halt = false; st.lock = 0; st.snr = 0; scan_pct = -1; { std::lock_guard<std::mutex> l(scr.m); std::fill(scr.px.begin(), scr.px.end(), 0xff000000u); scr.draw++; }
			state = ON; rt = std::thread([this] { int r = radio(file); if (r) fail("The Wi-Fi card stopped sending samples."); ended = true; });
		});
	}
	std::atomic<bool> ended{false};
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
		utsname u; uname(&u); std::string m = std::string("/usr/local/lib/wifi-fpv/modules/") + u.release + "/mt7925e.ko";
		return !t && !access(m.c_str(), F_OK) ? "" : "It has a MediaTek MT7925 Wi-Fi card. Support for it is experimental and has to be switched on: see the README.";
	}
	return (other.empty() ? std::string("It has no built-in Wi-Fi card that this app can use.") : "It has " + other + " Wi-Fi card.") + " Receiving needs a MediaTek MT7922 (also sold as AMD RZ616) or MT7921.";
}
static bool online_by_wifi() {                                        // would starting cut this computer off?
	std::ifstream f("/proc/net/route"); std::string l, best; int bm = 1 << 30; std::getline(f, l);
	while (std::getline(f, l)) { char d[32]; unsigned dst; int met; if (sscanf(l.c_str(), "%31s %x %*x %*x %*d %*d %d", d, &dst, &met) == 3 && !dst && met < bm) { bm = met; best = d; } }
	return !best.empty() && !access(("/sys/class/net/" + best + "/wireless").c_str(), F_OK);
}

struct Ui {
	Receiver rx; Canvas cv; SDL_Window *win = nullptr; SDL_Renderer *r = nullptr; SDL_Texture *vid = nullptr, *ovl = nullptr;
	int band = 4, vh = 0, port; int sheet = 0; bool full = false, wifi = false, shared = false; std::string ip, toast; double ttoast = 0, moved = 0, trec = 0; std::string conf;
	struct Hit { Rect q; int id; bool on; std::string tip; }; std::vector<Hit> hits; int hot = -1, focus = -1, press = -1; std::vector<uint32_t> buf;
	std::string nocard;
	enum { POWER = 1, FIND, RECORD, PHONE, FULL, UNSHARE, CLOSE, SIGNAL, MEASURE, PHOTO, COLOUR, NOISE, RESET, BAND = 100, CHAN = 200 };
	static constexpr float DIAL = 96, ROW = 72, LOW = 5636, HIGH = 5954;

	void say(const std::string &t) {
		toast = t; ttoast = now() + 5; const char *h = getenv("HOME"); size_t i;
		if (h && strlen(h) > 1 && (i = toast.find(h)) != std::string::npos) toast.replace(i, strlen(h), "~");
	}
	void save() { std::ofstream f(conf); f << want_mhz << " " << band << "\n"; }
	// what the Signal panel shows: the last minute, the worst moment, and how often the picture was lost
	struct Sig { std::deque<float> h; float low = 99; int lost = 0; bool had = false, weak = false; double next = 0; } sig;
	double lat_typ = 0, lat_fast = 0; int lat_n = -1;                   // last delay measurement; -1: never tried
	void sample(double t) {
		if (t < sig.next) return;
		sig.next = t + .5; bool l = st.lock; float v = st.snr; bool busy = scan_pct >= 0 || want_scan;
		if (busy) { sig = {}; return; }
		if (l) { sig.low = std::min(sig.low, v); sig.weak = v < (sig.weak ? 18 : 14); } else sig.weak = false;   // about where colour starts to fade
		if (sig.had && !l) sig.lost++;
		sig.had = l; if (!l && sig.h.empty()) return;
		sig.h.push_back(l ? v : -1); if (sig.h.size() > 121) sig.h.pop_front();
	}
	void colour_() { colour = !colour; say(colour ? "Colour on" : "Colour off"); }
	void noise_() { denoise = !denoise; say(denoise ? "Noise reduction on" : "Noise reduction off"); }
	bool want_lat = false;
	void tune(int m) { sig = {}; want_mhz = m; if (rx.state != Receiver::ON) st.mhz = m; save(); }
	void act(int id) {
		bool on = rx.state == Receiver::ON, scan = scan_pct >= 0;
		if (id == POWER) { if (!nocard.empty() && !on) return; if (on) rx.stop(); else { sig = {}; wifi = online_by_wifi(); rx.start(); } }
		else if (id == FIND && on && !scan) { scan_found = 0; for (auto &p : scan_pow) p = -200; scan_pct = 0; finding = true; want_scan = true; }
		else if (id == RECORD && on) want_rec = true;
		else if (id == PHONE && on) { if (sheet == 1) sheet = 0; else { sheet = 1; share(true); } }
		else if (id == SIGNAL && on) sheet = sheet == 2 ? 0 : 2;
		else if (id == MEASURE && on) want_lat = true;
		else if (id == PHOTO && on) say(snapshot());
		else if (id == COLOUR) colour_(); else if (id == NOISE) noise_(); else if (id == RESET) sig = {};
		else if (id == UNSHARE) { share(false); sheet = 0; } else if (id == CLOSE) sheet = 0;
		else if (id == FULL) { full = !full; SDL_SetWindowFullscreen(win, full ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0); }
		else if (id >= CHAN && !scan) tune(BANDS[band].mhz[id - CHAN]);
		else if (id >= BAND && id < BAND + 5) band = id - BAND;
	}
	bool finding = false;
	void share(bool on) {
		if (on == shared) return;
		if (on) { ip = lan_ip(); if (ip.empty() || !lan_open(ip, port)) { ip.clear(); return; } rx.tell("lan-on"); shared = true; } else { rx.tell("lan-off"); lan_close(); shared = false; }
	}
	void key(Rect q, int id, const std::string &t, bool on, bool strong = false, bool lit = false) {
		bool h = hot == id && on; Col bg = strong ? (h ? rgb8(0xfffaeb) : PAPER) : lit ? RED : h ? KEYHOT : KEY, fg = strong ? INK : lit ? rgb8(0xfff4ea) : TEXT; if (!on) { bg = rgb8(0x31332f); fg = rgb8(0x85847b); }
		cv.box(q, bg, 5); cv.text(q.x + q.w / 2, q.y + q.h / 2 + 5.5f, t, 16, fg, 1, .5f); if (focus == id) cv.box({q.x - 3, q.y - 3, q.w + 6, q.h + 6}, PAPER, 8, 2);
		hits.push_back({q, id, on, ""});
	}
	void dial(float y, float W0) {
		cv.box({0, y, W0, DIAL}, PAPER); auto X = [&](float m) { return 26 + (m - LOW) / (HIGH - LOW) * (W0 - 52); };
		float base = y + 66; int cur = st.mhz ? (int)st.mhz : (int)want_mhz;
		float top = -200, low = 200; for (auto &p : scan_pow) if (p > -190) { top = std::max<float>(top, p); low = std::min<float>(low, p); }
		if (top > -190) for (int k = 0; k < NSCAN; k++) if (scan_pow[k] > -190) {       // what the last search heard
			float v = (scan_pow[k] - low) / std::max(25.f, top - low); cv.box({X(SCANCH[k]) - 2.5f, base - 4 - v * 58, 5, 4 + v * 58}, rgb8(0x24251f, .22f)); }
		for (int m = 5640; m <= 5950; m += 5) { bool ten = m % 10 == 0, fifty = m % 50 == 0; float h = fifty ? 13 : ten ? 8 : 4; cv.box({X(m) - .5f, base, 1, h}, rgb8(0x24251f, fifty ? 1 : .55f));
			if (fifty) { char b[16]; snprintf(b, sizeof b, m == 5950 ? "%.2f GHz" : "%.2f", m / 1000.); cv.text(X(m), base + 26, b, 13, INK, 0, .5f); } }
		bool scan = scan_pct >= 0;
		for (int k = 0; k < 8; k++) {
			int m = BANDS[band].mhz[k]; bool me = m == cur; char b[8]; snprintf(b, sizeof b, "%s%d", BANDS[band].name, k + 1); Rect q{X(m) - 20, y + 8, 40, 50};
			if (hot == CHAN + k && !me && !scan) cv.box({X(m) - 17, y + 13, 34, 26}, rgb8(0x24251f, .12f), 4);
			if (focus == CHAN + k) cv.box({X(m) - 19, y + 11, 38, 30}, INK, 5, 2);
			if (!me) cv.text(X(m), y + 33, b, 20, INK, 1, .5f);
			hits.push_back({q, CHAN + k, !scan, ""});
		}
		cv.box({X(cur) - 1.25f, y, 2.5f, base - y + 14}, RED);                             // needle, with the channel on it
		std::string t = std::to_string(cur); for (int k = 0; k < 8; k++) if (BANDS[band].mhz[k] == cur) t = std::string(BANDS[band].name) + std::to_string(k + 1);
		float tw = cv.text(0, 0, t, 20, INK, 1, 0, false) + 16, tx = std::clamp(X(cur) - tw / 2, 4.f, W0 - tw - 4); cv.box({tx, y + 11, tw, 30}, RED, 4); cv.text(tx + tw / 2, y + 33, t, 20, rgb8(0xfff4ea), 1, .5f);
	}
	void controls(float y, float W0) {
		cv.box({0, y, W0, ROW}, CHASSIS); bool on = rx.state == Receiver::ON, scan = scan_pct >= 0; float x = 18, k = y + 17; const float H = 38;
		auto s = rx.state.load(); key({x, k, 84, H}, POWER, s == Receiver::ON ? "Stop" : s == Receiver::STARTING ? "Starting" : s == Receiver::STOPPING ? "Stopping" : "Start", s == Receiver::ON || (s == Receiver::OFF && nocard.empty()), true); x += 84 + 22;
		cv.text(x, k + 24.5f, "Band", 15, DIM); x += 40;
		for (int b = 0; b < 5; b++) { Rect q{x, k, 32, H}; bool me = b == band; if (hot == BAND + b || me) cv.box({x + 1, k + 4, 30, 30}, me ? PAPER : KEY, 4); cv.text(x + 16, k + 25, BANDS[b].name, 17, me ? INK : TEXT, 1, .5f); if (focus == BAND + b) cv.box({x - 1, k + 2, 34, 34}, PAPER, 6, 2); hits.push_back({q, BAND + b, true, ""}); x += 32; }
		x += 20; char b[64]; if (scan) snprintf(b, sizeof b, "Searching %d%%", (int)scan_pct);
		key({x, k, 122, H}, FIND, scan ? b : "Find signal", on && !scan); x += 130;
		if (rec.on) { int sec = now() - trec; snprintf(b, sizeof b, "Stop %d:%02d", sec / 60, sec % 60); } key({x, k, 92, H}, RECORD, rec.on ? b : "Record", on, false, rec.on); x += 100;
		key({x, k, 78, H}, SIGNAL, "Signal", on, sheet == 2); x += 86;
		key({x, k, 78, H}, PHONE, "Phone", on, sheet == 1); if (shared) cv.box({x + 64, k + 8, 7, 7}, viewers ? rgb8(0x7fb069) : DIM, 3.5f); x += 86;
		key({x, k, 100, H}, FULL, full ? "Exit" : "Full screen", true); x += 118;
		if (on && W0 - x > 90) {
			if (st.lock) { snprintf(b, sizeof b, "%.0f dB", (double)st.snr); cv.text(W0 - 18, k + 17, b, 19, TEXT, 1, 1); if (nant == 2) snprintf(b, sizeof b, "Antennas %.0f / %.0f", st.ant * 100, 100 - st.ant * 100); else snprintf(b, sizeof b, "One antenna"); cv.text(W0 - 18, k + 35, b, 13, DIM, 0, 1); }
			else cv.text(W0 - 18, k + 25, "No signal", 15, DIM, 0, 1);
		}
	}
	void middle(float W0, float H0) {                                   // words in place of a picture
		auto s = rx.state.load(); std::string a, b, e = rx.err();
		if (s == Receiver::OFF && !e.empty()) { a = "Couldn’t start"; b = e; }
		else if (s == Receiver::OFF && !nocard.empty()) { a = "This computer can’t receive"; b = nocard; }
		else if (s == Receiver::OFF) { a = "Receiver is off"; b = wifi ? "This computer is online through the same Wi-Fi card, so starting cuts its internet until you stop." : "Starting turns off this computer’s Wi-Fi and Bluetooth. They come back when you stop."; }
		else if (s == Receiver::STARTING) { a = "Switching the card over"; b = "Enter your password if you’re asked for it."; }
		else if (s == Receiver::STOPPING) { a = "Giving Wi-Fi back"; b = "This takes a few seconds."; }
		else if (scan_pct >= 0) { a = "Searching"; b = "Listening on every channel for a transmitter."; }
		else if (!st.lock) { a = "No video on " + std::to_string((int)st.mhz) + " MHz"; b = "Check that the transmitter is on, or press Find signal."; }
		else return;
		float x = std::max(40.f, W0 * .5f - 260), y = H0 * .44f; if (s == Receiver::ON) cv.box({0, 0, W0, H0}, rgb8(0x151614, .82f));
		cv.text(x, y, a, 38, TEXT, 1); cv.wrap(x, y + 36, 440, b, 18, DIM);
		if (s == Receiver::OFF) { std::string n; { std::lock_guard<std::mutex> l(newer_m); n = newer; } cv.text(20, H0 - 18, "Version " VERSION + (n.empty() ? "" : ". Version " + n + " is out: run git pull and install.sh"), 14, n.empty() ? DIM : TEXT); }
	}
	float panel(float W0, float H0, const char *title) {                // the paper sheet on the right; returns its text margin
		float w = 316, x = W0 - w; cv.box({x, 0, w, H0}, PAPER); hits.push_back({{x, 0, w, H0}, -2, false, ""}); cv.text(x + 28, 42, title, 24, INK, 1);
		Rect c{W0 - 44, 12, 32, 32}; if (hot == CLOSE) cv.box(c, rgb8(0x24251f, .12f), 5); cv.text(c.x + 16, c.y + 23, "×", 24, INK, 0, .5f); hits.push_back({c, CLOSE, true, ""});
		return x + 28;
	}
	void paperkey(Rect q, int id, const std::string &t, bool on = true) {   // on: filled, off: outlined
		if (on) cv.box(q, hot == id ? rgb8(0x3a3c33) : INK, 5); else { if (hot == id) cv.box(q, rgb8(0x24251f, .12f), 5); cv.box(q, INK, 5, 1.5f); }
		cv.text(q.x + q.w / 2, q.y + q.h / 2 + 5, t, 15, on ? PAPER : INK, 1, .5f); if (focus == id) cv.box({q.x - 3, q.y - 3, q.w + 6, q.h + 6}, RED, 8, 2); hits.push_back({q, id, true, ""});
	}
	void signal(float W0, float H0) {
		float x = panel(W0, H0, "Signal"), w = 260, top = 58, gh = 72; const Col soft = rgb8(0x55564c); char b[96];
		for (int d = 0; d <= 50; d += 25) { float y = top + gh - d / 50.f * gh; cv.box({x, y - .5f, w - 24, 1}, rgb8(0x24251f, .3f)); cv.text(x + w, y + 4, std::to_string(d), 12, soft, 0, 1); }
		float step = (w - 24) / 120, x0 = x + w - 24 - (sig.h.empty() ? 0 : sig.h.size() - 1) * step;
		for (size_t k = 0; k < sig.h.size(); k++) {
			float v = sig.h[k], X = x0 + k * step; if (v < 0) { cv.box({X - step / 2, top + gh - 5, step, 5}, RED); continue; }   // red: no picture
			auto Y = [&](float s) { return top + gh - std::clamp(s, 0.f, 50.f) / 50 * gh; }; float y = Y(v), p = k && sig.h[k - 1] >= 0 ? Y(sig.h[k - 1]) : y;
			cv.box({X - step, std::min(y, p) - 1, step + .5f, std::fabs(y - p) + 2}, INK);
		}
		if (sig.h.empty()) cv.text(x, top + gh + 24, "Waiting for a picture", 15, INK);
		else { if (sig.low < 99) { snprintf(b, sizeof b, "Lowest %.0f dB", sig.low); cv.text(x, top + gh + 24, b, 15, INK, 1); } cv.text(x + 100, top + gh + 24, !sig.lost ? "never lost" : sig.lost == 1 ? "lost once" : "lost " + std::to_string(sig.lost) + " times", 15, INK);
			Rect q{x + w - 74, top + gh + 8, 74, 24}; if (hot == RESET) cv.box(q, rgb8(0x24251f, .12f), 4); if (focus == RESET) cv.box(q, INK, 4, 2); cv.text(x + w - 6, top + gh + 24, "Start over", 14, INK, 1, 1); hits.push_back({q, RESET, true, ""}); }
		float y = 178; if (nant == 2 && st.lock) { float a = st.ant * w; cv.box({x, y, std::max(0.f, a - 1), 8}, INK); cv.box({x + a + 1, y, std::max(0.f, w - a - 1), 8}, soft); cv.text(x, y + 24, "Antenna 1", 13, soft); cv.text(x + w, y + 24, "Antenna 2", 13, soft, 0, 1); }
		y = 240; cv.text(x, y, "Delay", 18, INK, 1);
		if (lat_n > 0) { snprintf(b, sizeof b, "%.0f ms", lat_typ); cv.text(x + w, y, b, 18, INK, 1, 1); snprintf(b, sizeof b, "Fastest %.0f ms, from %d flashes. Camera to screen.", lat_fast, lat_n); cv.wrap(x, y + 21, w, b, 14, soft); }
		else cv.wrap(x, y + 21, w, lat_n ? "Hold the drone’s camera up to this window. It flashes for 12 seconds." : "The flashes didn’t show in the picture. Move the camera closer.", 14, soft);
		paperkey({x, y + 54, w, 34}, MEASURE, lat_n > 0 ? "Measure again" : "Measure delay");
		y = 364; cv.text(x, y, "Picture", 18, INK, 1); paperkey({x, y + 12, 126, 34}, COLOUR, colour ? "Colour on" : "Colour off", colour); paperkey({x + 134, y + 12, 126, 34}, NOISE, denoise ? "Denoise on" : "Denoise off", denoise);
		paperkey({x, y + 54, w, 34}, PHOTO, "Save picture");
	}
	void phone(float W0, float H0) {
		float w = 316, px = panel(W0, H0, "Watch on your phone");
				if (!shared) { cv.wrap(px, 74, w - 56, "This computer isn’t connected to your home network. Plug in a network cable, then open this again.", 16, INK); return; }
		std::string url = "http://" + ip + ":" + std::to_string(port); float yy = cv.wrap(px, 74, w - 56, "Scan with a phone that’s on the same Wi-Fi network.", 16, INK) + 22;
		auto q = qr(url); float side = H0 < 540 ? 210 : 260, k = std::floor((side - 60) / 25 * cv.s) / cv.s; cv.box({px, yy, side, side}, rgb8(0xffffff));
		for (size_t j = 0; j < q.size(); j++) for (size_t i = 0; i < q.size(); i++) if (q[j][i]) cv.box({px + 30 + i * k, yy + 30 + j * k, k, k}, INK);
		yy += side + 28; cv.text(px, yy, url.substr(7), 18, INK, 1); yy = cv.wrap(px, yy + 26, w - 56, "Anyone on your network can watch and change channel while this is on.", 14, rgb8(0x55564c));
		paperkey({px, yy + 18, 120, 36}, UNSHARE, "Turn off");
	}
	std::string signature(int w, int h, bool bar) {
		char b[512]; auto s = rx.state.load(); bool on = s == Receiver::ON; std::string pw; if (scan_pct >= 0 || finding) pw = std::to_string((int)scan_pct);
		snprintf(b, sizeof b, "%d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d ", w, h, bar, (int)s, band, (int)st.mhz, (int)want_mhz, hot, focus, sheet, shared, (int)(viewers > 0), full, wifi, on ? (int)st.lock : 0, on ? (int)lround(st.snr) : 0, on ? (int)lround(st.ant * 20) : 0, rec.on ? int(now() - trec) : -1, (int)scan_pct);
		if (sheet == 2) { char c[96]; snprintf(c, sizeof c, " %f %d %d %d %d %d %f", sig.next, (int)colour, (int)denoise, lat_n, (int)sig.h.size(), sig.lost, lat_typ); pw += c; }
		pw += sig.weak ? "w" : ""; { std::lock_guard<std::mutex> l(newer_m); pw += newer; }
		return b + pw + (now() < ttoast ? toast : "") + rx.err();
	}
	int run(const std::string &file, const std::string &dir, const std::string &helper, int prt, bool autostart) {
		port = prt; rx.file = file; rx.helper = helper; if (!cv.load(dir)) return 1;
		const char *xc = getenv("XDG_CONFIG_HOME"); std::string cd = xc && *xc ? xc : std::string(getenv("HOME") ? getenv("HOME") : "/tmp") + "/.config"; mkdir(cd.c_str(), 0700); conf = cd + "/wifi-fpv";
		{ std::ifstream f(conf); int m, b; if (f >> m >> b && m >= 5640 && m <= 5945 && b >= 0 && b < 5) { if (!mhz_given) want_mhz = m; band = b; } } st.mhz = (int)want_mhz;
		SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear"); SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1"); setenv("SDL_VIDEO_X11_WMCLASS", "wifi-fpv", 1); SDL_SetHint(SDL_HINT_APP_NAME, "Wi-Fi FPV"); SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
		if (SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "window: %s\n", SDL_GetError()); return 1; }
		int w0 = 1000, h0 = 750 + DIAL + ROW; SDL_Rect u; if (!SDL_GetDisplayUsableBounds(0, &u) && u.h < h0 + 40) { h0 = std::max(660, u.h - 60); w0 = std::max(960, int(h0 - DIAL - ROW) * 4 / 3); }
		win = SDL_CreateWindow("Wi-Fi FPV", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w0, h0, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
		if (win) SDL_SetWindowMinimumSize(win, 960, 660);
		r = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED) : nullptr; if (win && !r) r = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);   // no vsync: less delay
		if (!r) { fprintf(stderr, "window: %s\n", SDL_GetError()); return 1; }
		SDL_Cursor *hand = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_HAND), *arrow = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
		if (updates && file.empty()) check_update();
		if (file.empty()) nocard = missing_card();
		wifi = online_by_wifi(); if (autostart && nocard.empty()) rx.start();
		std::string drawn; uint64_t seen = 0; std::vector<uint32_t> px; double tdraw = 0, flip = 0, tend = 0; bool white = false, wasrec = false, closing = false; int ow = 0, oh = 0; bool dirty = true, laton = false;
		for (;;) {
			SDL_Event e; double t = now();
			while (SDL_PollEvent(&e)) {
				if (e.type == SDL_QUIT) closing = true;
				if (e.type == SDL_WINDOWEVENT || e.type == SDL_RENDER_TARGETS_RESET) dirty = true;
				int ww, wh, rw, rh; SDL_GetWindowSize(win, &ww, &wh); SDL_GetRendererOutputSize(r, &rw, &rh);
				auto at = [&](int mx, int my) { for (size_t k = hits.size(); k--;) if (hits[k].q.has(mx, my)) return hits[k].on ? hits[k].id : -1; return -1; };
				if (e.type == SDL_MOUSEMOTION) { hot = at(e.motion.x, e.motion.y); moved = t; SDL_SetCursor(hot > 0 ? hand : arrow); }
				if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_LEAVE) hot = -1;
				if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) { focus = -1; int id = at(e.button.x, e.button.y); bool blank = std::none_of(hits.begin(), hits.end(), [&](Hit &h) { return h.q.has(e.button.x, e.button.y); }); press = id; if (blank && e.button.clicks == 2) act(FULL); }
				// Act on release: while the button is down the desktop can't open its password dialog
				if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT) { int id = at(e.button.x, e.button.y); if (id > 0 && id == press) act(id); press = -1; }
				if (e.type != SDL_KEYDOWN || e.key.repeat) continue;
				auto k = e.key.keysym.sym; bool on = rx.state == Receiver::ON;
				if (k == SDLK_TAB) { std::vector<int> v; for (auto &h : hits) if (h.on) v.push_back(h.id); if (!v.empty()) { auto i = std::find(v.begin(), v.end(), focus); int d = e.key.keysym.mod & KMOD_SHIFT ? -1 : 1, n = v.size(); focus = i == v.end() ? v[d > 0 ? 0 : n - 1] : v[(i - v.begin() + d + n) % n]; moved = t; } }
				else if ((k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE) && focus > 0) act(focus);
				else if (k == SDLK_RETURN && !on) act(POWER);
				else if (k == SDLK_ESCAPE) { if (sheet) sheet = 0; else if (full) act(FULL); }
				else if (k == SDLK_q && (e.key.keysym.mod & KMOD_CTRL)) closing = true;
				else if (k == SDLK_f || k == SDLK_F11) act(FULL); else if (k == SDLK_s) act(FIND); else if (k == SDLK_r) act(RECORD); else if (k == SDLK_p) act(PHONE); else if (k == SDLK_t) act(SIGNAL); else if (k == SDLK_i) act(PHOTO);
				else if ((k == SDLK_LEFT || k == SDLK_RIGHT) && scan_pct < 0) {              // next channel up or down the dial
					int cur = want_mhz, best = 0; for (int m : BANDS[band].mhz) if (k == SDLK_RIGHT ? m > cur && (!best || m < best) : m < cur && m > best) best = m; if (best) tune(best); }
				else if (k == SDLK_c) colour_(); else if (k == SDLK_n) noise_();
				else if (k == SDLK_l) act(MEASURE);
			}
			if (want_lat && !lat.on) { std::lock_guard<std::mutex> l(lat.m); lat.flips.clear(); lat.s.clear(); lat.on = true; white = false; flip = t + 1; tend = t + 13; }
			want_lat = false; if (rx.state == Receiver::ON) sample(t);
			if (quit) closing = true;
			if (closing) { if (rx.state == Receiver::ON) { if (shared) share(false); rx.stop(); } if (rx.state == Receiver::OFF) break; }
			if (rx.ended && rx.state == Receiver::ON) { if (shared) share(false); sheet = 0; rx.stop(); }
			if (rx.state != Receiver::ON && (sheet || shared)) { sheet = 0; if (shared) { lan_close(); shared = false; } }
			if (rec.on && !wasrec) trec = t;
			if (wasrec != rec.on) { wasrec = rec.on; std::lock_guard<std::mutex> l(rec.m); say(rec.msg); }
			else if (!rec.on) { std::lock_guard<std::mutex> l(rec.m); if (!rec.msg.empty() && rec.fresh) say(rec.msg); rec.fresh = false; }
			if (finding && scan_pct < 0 && !want_scan) { finding = false; int f = scan_found; if (f) { save(); bool in = false; for (int m : BANDS[band].mhz) in |= m == f; for (int b = 4; b >= 0 && !in; b--) for (int m : BANDS[b].mhz) if (m == f) { band = b; in = true; break; } say("Found video on " + std::to_string(f) + " MHz"); } else say("No transmitter found. Is it switched on?"); }
			int rw, rh, ww, wh; SDL_GetRendererOutputSize(r, &rw, &rh); SDL_GetWindowSize(win, &ww, &wh); float sc = float(rw) / std::max(1, ww);
			if (lat.on) {                                                               // flashes about 1.5 times a second
				if (t > flip) { white = !white; flip = t + .55 + .1 * (rand() / (double)RAND_MAX); std::lock_guard<std::mutex> l(lat.m); lat.flips.push_back(now()); }
				SDL_SetRenderDrawColor(r, white * 255, white * 255, white * 255, 255); SDL_RenderClear(r); SDL_RenderPresent(r);
				if (t > tend || closing || rx.state != Receiver::ON) { lat.on = false; std::lock_guard<std::mutex> l(lat.m); auto [ms, n] = latency(lat.flips, lat.s); char b[160]; lat_n = n; lat_typ = ms; lat_fast = lat_min; sig = {}; if (n) snprintf(b, sizeof b, "Delay: %.0f ms typical, %.0f ms fastest", ms, lat_min); else snprintf(b, sizeof b, "Couldn’t measure. Point the camera at this window from close up."); say(b); ttoast = now() + 15; puts(b); fflush(stdout); }
				SDL_Delay(1); laton = true; continue;
			}
			if (laton) { laton = false; dirty = true; }
			bool on = rx.state == Receiver::ON, fresh; int h; double born;
			{
				std::unique_lock<std::mutex> l(scr.m); scr.c.wait_for(l, std::chrono::milliseconds(on ? 20 : 12), [&] { return scr.draw != seen; });
				fresh = scr.draw != seen; seen = scr.draw; h = scr.h; born = scr.t; if (fresh) px.assign(scr.px.begin(), scr.px.begin() + W * h);
			}
			if (h != vh || !vid) { if (vid) SDL_DestroyTexture(vid); vid = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, W, h); vh = h; fresh = true; px.resize(W * h, 0xff000000u); }
			if (fresh) SDL_UpdateTexture(vid, nullptr, px.data(), W * 4);
			bool bar = !full || t - moved < 2.5 || !on || !st.lock; if (full) SDL_ShowCursor(bar); else SDL_ShowCursor(1);
			float low = DIAL + ROW, H0 = full ? (bar ? wh - low : wh) : wh - low; t = now();
			if (t - tdraw > .03) {
				std::string n = signature(rw, rh, bar);
				if (n != drawn) {
					drawn = n; tdraw = t; cv.begin(rw, rh, sc); hits.clear(); middle(ww, H0);
					if (t < ttoast && !toast.empty()) { float tw = cv.text(0, 0, toast, 16, TEXT, 0, 0, false); cv.box({16, H0 - 50, tw + 28, 36}, rgb8(0x151614, .9f), 5); cv.text(30, H0 - 26.5f, toast, 16, TEXT); }
					if (on && st.lock && sig.weak) { cv.box({16, 16, 108, 32}, RED, 5); cv.text(70, 37.5f, "Weak signal", 16, rgb8(0xfff4ea), 1, .5f); }
					if (sheet == 1) phone(ww, H0); else if (sheet == 2) signal(ww, H0);
					if (bar) { dial(H0, ww); controls(H0 + DIAL, ww); }
					cv.pixels(buf); if (ow != rw || oh != rh || !ovl) { if (ovl) SDL_DestroyTexture(ovl); ovl = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, rw, rh); SDL_SetTextureBlendMode(ovl, SDL_BLENDMODE_BLEND); ow = rw; oh = rh; }
					SDL_UpdateTexture(ovl, nullptr, buf.data(), rw * 4); dirty = true;
				}
			}
			if (!fresh && !dirty) continue;
			dirty = false;
			int ah = full ? rh : int(H0 * sc), dw = std::min(rw, ah * 4 / 3), dh = dw * 3 / 4; SDL_Rect d{(rw - dw) / 2, (ah - dh) / 2, dw, dh};
			SDL_SetRenderDrawColor(r, 0x15, 0x16, 0x14, 255); SDL_RenderClear(r); if (on) SDL_RenderCopy(r, vid, nullptr, &d); if (ovl) SDL_RenderCopy(r, ovl, nullptr, nullptr); SDL_RenderPresent(r);
			if (fresh && on && st.lock) swms = swms + .01 * ((now() - born) * 1e3 - swms);   // from samples to the graphics card
		}
		rx.wait(); SDL_Quit(); return 0;
	}
};
