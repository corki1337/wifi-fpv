// SPDX-License-Identifier: MIT
// Live analog FPV video from the raw samples of a Wi-Fi card: 40 MS/s IQ in, picture out. Receive only.
#include <dirent.h>
#include <SDL2/SDL.h>
#include <algorithm>
#include <array>
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <poll.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <csignal>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <jpeglib.h>
#include <memory>
#include <mutex>
#include <netinet/tcp.h>
#include <sstream>
#include <string>
#include <sys/ioctl.h>
#include <errno.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include "../third_party/mt7921_sdr_ioctl.h"

using Clock = std::chrono::steady_clock;
static double now() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }
static constexpr double FS = 20e6;              // after decimation
static constexpr int W = 640;
static constexpr int D1 = 24, L1 = 31;          // filter lengths
static constexpr size_t CHUNK = 1 << 20;        // bytes per read

static std::atomic<bool> quit{false}, halt{false};   // quit: the whole program, halt: only the receiver
static bool mhz_given = false;
static const int SCANCH[] = {5645, 5658, 5665, 5685, 5695, 5705, 5725, 5732, 5740, 5745, 5752, 5760, 5769, 5780, 5785, 5790, 5800, 5806, 5820, 5828, 5840, 5843, 5847, 5860, 5865, 5880, 5885, 5905, 5917, 5925, 5945};
static constexpr int NSCAN = sizeof SCANCH / sizeof *SCANCH;
static std::atomic<float> scan_pow[NSCAN];       // dB, what the last search heard; -200: nothing yet
static std::atomic<int> want_mhz{5917};
static std::atomic<bool> deemph{false}, colour{true}, denoise{true}, autobw{true};
// What the window does with the picture; the presets (Low delay, Spectate) set these together, see ui.h
static std::atomic<bool> wholepic{false}, smoothmotion{false}, vivid{false}, sharpen{false};   // wholepic: show finished pictures, not lines as they arrive
static std::atomic<float> vividness{1}, sharpness{1}, brightness{0};      // how strong, by the sliders: 1 as designed; brightness -1..1
static std::atomic<bool> ai_on{false};           // the neural network cleans the picture
static int nant = 2; static std::string ai_size = "auto"; static float testhz = 0;       // testhz: pretend the monitor is this fast
// The card notches out the middle of its band (DC), and an FM carrier keeps crossing it: tune beside the channel and shift back digitally
static int off = 9;                             // MHz
static struct Stat { std::atomic<double> fps{0}, peak{0}, load{0}; std::atomic<double> snr{0}, ant{0}; std::atomic<int> col{0}, narrow{0}; std::atomic<int> lock{0}, mhz{0}, gain{0}, lines{262}; std::atomic<uint64_t> skipped{0}; } st;

struct Frame { std::vector<uint8_t> jpg; uint64_t id = 0; };
static std::mutex fm; static std::condition_variable fc; static std::shared_ptr<Frame> cur;

// The screen: full height (both fields), filled in strips as lines arrive
static constexpr int STRIP = 40;                // for the delay meter and test dumps
static int DS = 8;                              // lines per window update (8 = 0.5 ms)
static struct Screen { std::mutex m; std::condition_variable c; std::vector<uint32_t> px = std::vector<uint32_t>(W * 576, 0xff000000u), whole = px; bool held = false, shift = false; uint64_t fields = 0; int h = 480; uint64_t seq = 0, draw = 0; double t = 0; } scr;   // whole: the last finished field, shown instead (held) when only whole pictures are wanted
static std::atomic<double> arrive{0}, swms{0};   // when the last samples came; delay added by this program
static std::atomic<int> viewers{0};

// Delay meter: the window flashes, the drone's camera watches it, and we look for the change in the picture the window would show.
// Both times are taken when the monitor gets them, so everything in between counts, the wait for the monitor too.
struct Sample { double t; int strip; float y; };
static struct Lat { std::mutex m; std::atomic<bool> on{false}; std::vector<double> flips; std::vector<Sample> s; } lat;

// typical delay in ms, over the whole height of the picture, and how many flashes were seen; flips alternate between white and black
static double lat_min = 0, lat_rise = 0;         // fastest reaction (10th percentile); how long the picture is between dark and bright
static std::pair<double, int> latency(const std::vector<double> &fl, const std::vector<Sample> &s) {
	std::vector<Sample> by[36]; for (auto &x : s) if (x.strip >= 0 && x.strip < 36) by[x.strip].push_back(x);
	std::vector<double> d[36], all; float contrast[36] = {}, best = 0; int n = 0;
	for (int k = 0; k < 36; k++) {
		int nc = 0; auto from = [&](double t) { return std::upper_bound(by[k].begin(), by[k].end(), t, [](double a, const Sample &x) { return a < x.t; }); };
		auto level = [&](double t, float &m) { float q = 0; int c = 0; for (auto i = from(t - .1), e = from(t); i < e; i++) { q += i->y; c++; } m = c ? q / c : 0; return c > 0; };
		for (size_t f = 1; f + 1 < fl.size(); f++) {
			float a, b; if (!level(fl[f], a) || !level(fl[f + 1], b)) continue;        // just before a flash, and at its end
			contrast[k] += std::fabs(b - a); nc++; if (std::fabs(b - a) < 12) continue;
			for (auto i = from(fl[f]); i != by[k].end(); i++) if ((i->y - a) / (b - a) > .5f) { d[k].push_back((i->t - fl[f]) * 1e3); break; }
		}
		if (nc) contrast[k] /= nc;
		if (d[k].size() >= 5) best = std::max(best, contrast[k]);
	}
	for (int k = 0; k < 36; k++) if (d[k].size() >= 5 && contrast[k] > .6f * best) { all.insert(all.end(), d[k].begin(), d[k].end()); n = std::max<int>(n, d[k].size()); }   // where the camera saw the window well
	if (all.empty()) return {0, 0};
	std::sort(all.begin(), all.end()); size_t cut = all.size() / 10; lat_min = all[cut]; double sum = 0; for (size_t k = cut; k < all.size() - cut; k++) sum += all[k];
	double mid = 0; int nm = 0;                            // how long the picture is between dark and bright: the camera's exposure, for the most part
	for (int k = 0; k < 36; k++) if (d[k].size() >= 5 && contrast[k] > .6f * best) for (size_t f = 1; f + 1 < fl.size(); f++) {
		auto at = [&](double t) { return std::upper_bound(by[k].begin(), by[k].end(), t, [](double a, const Sample &x) { return a < x.t; }); };
		float a = 0, b = 0; int na = 0, nb = 0; for (auto i = at(fl[f] - .1), e = at(fl[f]); i < e; i++) { a += i->y; na++; } for (auto i = at(fl[f + 1] - .1), e = at(fl[f + 1]); i < e; i++) { b += i->y; nb++; }
		if (!na || !nb || std::fabs(b / nb - a / na) < 12) continue;
		a /= na; b /= nb; nm++; for (auto i = at(fl[f]); i != by[k].end() && i + 1 != by[k].end() && i->t < fl[f] + .2; i++) if (float q = (i->y - a) / (b - a); q > .1f && q < .9f) mid += (i + 1)->t - i->t;
	}
	lat_rise = nm ? mid / nm / .8 * 1e3 : 0;
	return {sum / (all.size() - 2 * cut), n};             // the mean without the extremes: with vsync the values come in steps, and a median would jump
}

static std::string recdir;
static std::string exedir() { char e[512]; ssize_t n = readlink("/proc/self/exe", e, sizeof e - 1); std::string d(e, std::max<ssize_t>(n, 0)); return d.substr(0, d.rfind('/')); }
// Recording: its own thread and ffmpeg, so the picture is never held up
static struct Rec {
	std::mutex m; std::condition_variable c; std::deque<std::vector<uint32_t>> q; std::atomic<bool> on{false}; bool stop = false, fresh = false; std::thread th; std::string file, msg; int h = 480;
	void push(const uint32_t *px, int hh) {
		std::lock_guard<std::mutex> l(m); if (!on || stop) return;
		if (hh != h) { stop = true; c.notify_all(); return; }
		if (q.size() < 30) q.emplace_back(px, px + W * h);
		c.notify_all();
	}
	static double freegb(const std::string &d) { struct statvfs v; return statvfs(d.c_str(), &v) ? 0 : v.f_bavail * (double)v.f_frsize / 1e9; }
	static std::string videos() {
		char b[512] = ""; if (FILE *f = popen("xdg-user-dir VIDEOS 2>/dev/null", "r")) { if (!fgets(b, sizeof b, f)) b[0] = 0; pclose(f); }
		std::string d(b); while (!d.empty() && d.back() == '\n') d.pop_back(); if (d.empty()) d = getenv("HOME") ? getenv("HOME") : "."; return d + "/FPV";
	}
	static std::string ffmpeg() {
		const char *e = getenv("FFMPEG"), *h = getenv("HOME"), *pa = getenv("PATH"); if (e && *e) return e;
		std::string l = pa ? pa : ""; for (const char *x : {"/.local/bin", "/bin", "/tools/bin"}) if (h) l += ":" + std::string(h) + x;
		for (size_t i = 0; i < l.size();) { size_t k = std::min(l.find(':', i), l.size()); std::string f = l.substr(i, k - i) + "/ffmpeg"; if (!access(f.c_str(), X_OK)) return f; i = k + 1; }
		return "";
	}
	void toggle(int hh) {
		if (on) { { std::lock_guard<std::mutex> l(m); stop = true; } c.notify_all(); return; }
		if (th.joinable()) th.join();
		std::string dir = recdir.empty() ? videos() : recdir; mkdir(dir.c_str(), 0755);
		if (freegb(dir) < 1.5) { note("Not recording: less than 1.5 GB free on disk"); return; }
		if (ffmpeg().empty()) { note("Not recording: ffmpeg isn’t installed"); return; }
		time_t t = time(nullptr); char b[64]; strftime(b, sizeof b, "/fpv-%Y%m%d-%H%M%S.mkv", localtime(&t));
		file = dir + b; h = hh; stop = false; q.clear(); on = true; note("Recording to " + file); th = std::thread([this] { run(); });
	}
	void note(const std::string &x) { { std::lock_guard<std::mutex> l(m); msg = x; fresh = true; } puts(x.c_str()); fflush(stdout); }
	void run() {
		int p[2]; if (pipe2(p, O_CLOEXEC)) { on = false; return; }
		std::string fp = ffmpeg(); const char *ff = fp.c_str();
		std::string sz = std::to_string(W) + "x" + std::to_string(h); const char *rate = h == 576 ? "50" : "60000/1001"; double fps = h == 576 ? 50 : 59.94;
		pid_t pid = fork();
		if (!pid) {
			setsid(); dup2(p[0], 0);              // Ctrl+C is for us, not for ffmpeg
			// not every ffmpeg can write H.264 (Fedora's): take the first encoder that works
			execl("/bin/sh", "sh", "-c", "for e in 'libx264 -preset veryfast -crf 19' 'libopenh264 -b:v 8M' 'mpeg4 -q:v 3'; do"
				" \"$0\" -loglevel quiet -f lavfi -i color=s=320x240 -frames:v 1 -pix_fmt yuv420p -c:v $e -f null - </dev/null && break; done;"
				" exec \"$0\" -loglevel error -f rawvideo -pix_fmt bgr0 -s $1 -r $2 -i - -c:v $e -threads 4 -pix_fmt yuv420p \"$3\"", ff, sz.c_str(), rate, file.c_str(), (char *)nullptr);
			_exit(127);
		}
		close(p[0]); std::vector<uint32_t> last(W * h, 0xff000000u); double t0 = now(), tf = t0; long cnt = 0; bool ok = pid > 0; const char *why = "";
		auto put = [&](const std::vector<uint32_t> &f) {
			auto b = (const char *)f.data(); size_t n = f.size() * 4; while (n && ok) { ssize_t k = write(p[1], b, n); if (k <= 0) { ok = false; why = " (ffmpeg stopped)"; } else { b += k; n -= k; } } cnt++; };
		while (ok) {
			std::unique_lock<std::mutex> l(m); c.wait_for(l, std::chrono::milliseconds(50), [&] { return stop || !q.empty(); });
			if (!q.empty()) { last = std::move(q.front()); q.pop_front(); l.unlock(); put(last); }
			else { bool st = stop; l.unlock(); if (st) break; }
			while (ok && cnt < (now() - t0) * fps - 8) put(last);     // no signal: repeat the picture to keep time
			if (now() - tf > 2) { tf = now(); if (freegb(file.substr(0, file.rfind('/'))) < 1) { why = " (disk almost full)"; break; } }
		}
		close(p[1]); int st = 0; if (pid > 0) waitpid(pid, &st, 0); if (pid < 0 || st) why = " (ffmpeg error)";
		on = false; char b[80]; snprintf(b, sizeof b, ", %.0f s", cnt / fps); note((st ? "Recording failed: " : "Saved ") + file + b + why);
	}
	void finish() { { std::lock_guard<std::mutex> l(m); stop = true; } c.notify_all(); if (th.joinable()) th.join(); }
} rec;
static std::vector<uint8_t> encode(const uint32_t *px, int h, int quality);
static std::string snapshot() {                  // the picture on screen, as a file; returns what to tell the user
	std::vector<uint32_t> px; int h; { std::lock_guard<std::mutex> l(scr.m); px = scr.px; h = scr.h; }
	std::string dir = recdir.empty() ? Rec::videos() : recdir; mkdir(dir.c_str(), 0755);
	time_t t = time(nullptr); char b[64]; strftime(b, sizeof b, "/fpv-%Y%m%d-%H%M%S.jpg", localtime(&t));
	auto j = encode(px.data(), h, 92); std::ofstream f(dir + b, std::ios::binary); f.write((const char *)j.data(), j.size()); f.close();
	return f ? "Saved " + dir + b : "Couldn’t save the picture in " + dir;
}
static std::atomic<bool> want_rec{false}, want_scan{false};
static std::atomic<int> scan_pct{-1}, scan_found{0};   // -1: not searching; channel found, or 0
static std::atomic<bool> scan_stop{false};       // somebody has chosen already

// Who is on air: what the last search heard, one entry for each transmitter
struct Heard { int mhz = 0; double pw = 0, o = 0; float snr = 0; std::shared_ptr<std::vector<uint32_t>> px; int h = 480; };   // power, how far off its middle (MHz), a picture from it
static struct { std::mutex m; std::vector<Heard> list; std::atomic<int> ver{0}; } onair;
static float alike(const Heard &a, const Heard &b) {                       // do two pictures show the same? 1: yes. By brightness, on a grid of 16 x 12
	if (!a.px || !b.px) return 0;
	double s[5] = {}; for (int j = 0; j < 12; j++) for (int i = 0; i < 16; i++) {
		double v[2]; for (int k = 0; k < 2; k++) { const Heard &q = k ? b : a; long n = 0; for (int y = 0; y < 20; y += 2) for (int x = 0; x < 40; x += 4) n += (*q.px)[(j * q.h / 12 + y) * W + i * (W / 16) + x] >> 8 & 255; v[k] = n / 100.; }
		s[0] += v[0]; s[1] += v[1]; s[2] += v[0] * v[0]; s[3] += v[1] * v[1]; s[4] += v[0] * v[1]; }
	const double n = 192, c = s[4] / n - s[0] * s[1] / n / n, d = (s[2] / n - s[0] * s[0] / n / n) * (s[3] / n - s[1] * s[1] / n / n); return d > 1 ? c / std::sqrt(d) : 0;
}
// A strong transmitter is heard on the channels around its own too, and, folded over by the card, 40 MHz away. Keeps one of each
static std::vector<Heard> tell_apart(std::vector<Heard> c) {
	std::vector<Heard> out;
	while (!c.empty()) {
		Heard top = *std::max_element(c.begin(), c.end(), [](auto &a, auto &b) { return a.pw < b.pw; }), best = top;
		for (auto &k : c) if (std::abs(k.mhz - top.mhz) < 28 && k.pw > top.pw / 2 && k.o < best.o) best = k;       // about as strong: the one with the picture in the middle
		c.erase(std::remove_if(c.begin(), c.end(), [&](auto &k) {
			int d = std::abs(k.mhz - best.mhz); return d < 28 || std::abs(k.mhz - top.mhz) < 28 || (d >= 34 && d <= 46 && (k.pw < top.pw / 300 || (k.pw < top.pw / 10 && (k.o > 1 || alike(k, best) > .9f)))); }), c.end());
		if (out.empty() || best.snr >= 7) out.push_back(best);           // beside a good one, a few lines in the snow are more likely its echo
	}
	return out;
}
static std::atomic<double> remote_ms{0};         // phone: from sending a field to hearing that it is drawn

static void lowpass(float *h, int n, double cut) {   // Blackman window, cut relative to fs
	double s = 0;
	for (int i = 0; i < n; i++) {
		double t = i - (n - 1) / 2., x = t ? std::sin(2 * M_PI * cut * t) / (M_PI * t) : 2 * cut;
		double w = .42 - .5 * std::cos(2 * M_PI * (i + .5) / n) + .08 * std::cos(4 * M_PI * (i + .5) / n);
		h[i] = x * w; s += h[i];
	}
	for (int i = 0; i < n; i++) h[i] /= s;
}

static inline float atan2f_fast(float y, float x) {
	float ax = std::fabs(x), ay = std::fabs(y), mx = std::max(ax, ay) + 1e-9f, mn = std::min(ax, ay), a = mn / mx, s = a * a;
	float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
	r = ay > ax ? 1.57079637f - r : r;
	r = x < 0 ? 3.14159274f - r : r;
	return y < 0 ? -r : r;
}

struct Demod {
	static constexpr int LC = 32;
	float h1[D1], h2[L1], h3[L1], hc[LC]; std::vector<float> i[2], q[2], a[2], b[2], ci, cq, di, dq, f;
	size_t hist = 0; float li = 1, lq = 0, x1 = 0, y1 = 0, w[4] = {1, 0, 0, 0}, R[4] = {0, 0, 0, 0}; bool narrow = false;
	Demod() {
		lowpass(h1, D1, 8.5 / 40); lowpass(h2, L1, 3.2 / 20); lowpass(h3, L1, 5.2 / 20); lowpass(hc, LC, 4.5 / 20);
		for (int k = 0; k < 40; k++) { mc[k] = std::cos(2 * M_PI * off * k / 40); ms[k] = -std::sin(2 * M_PI * off * k / 40); }   // off/40 MHz repeats every 40 samples
		f.assign(L1 - 1, 0.f); ci.assign(LC - 1, 0.f); cq.assign(LC - 1, 0.f);
	}
	float power = 0;                             // power in the channel, after the filters
	float peak = 0, mc[40], ms[40]; unsigned ph = 0;
	// appends video, in MHz of deviation, to v (brightness and sync, 3.2 MHz) and vw (with colour, 5.2 MHz)
	void run(const uint32_t *wd, size_t words, std::vector<float> &v, std::vector<float> &vw) {
		size_t n = words / nant, tot = hist + n, m = tot < D1 ? 0 : (tot - D1) / 2 + 1; float pk = 0;
		for (int c = 0; c < nant; c++) {
			i[c].resize(tot); q[c].resize(tot); a[c].resize(m); b[c].resize(m);
			float *I = i[c].data() + hist, *Q = q[c].data() + hist;
			for (size_t k = 0; k < n; k++) {
				uint32_t x = wd[k * nant + c]; I[k] = float(int32_t(x << 2) >> 18); Q[k] = float(int32_t(x << 18) >> 18);
				pk = std::max(pk, std::max(std::fabs(I[k]), std::fabs(Q[k])));
			}
			if (off) for (size_t k = 0; k < n; k += 40) {
				float t[40], u[40]; int e = std::min<size_t>(40, n - k);
				for (int j = 0; j < e; j++) { unsigned z = (ph + j) % 40; t[j] = mc[z]; u[j] = ms[z]; }
				for (int j = 0; j < e; j++) { float x = I[k + j], y = Q[k + j]; I[k + j] = x * t[j] - y * u[j]; Q[k + j] = x * u[j] + y * t[j]; }
			}
			for (size_t k = 0; k < m; k++) {
				float x = 0, y = 0; const float *pi = &i[c][2 * k], *pq = &q[c][2 * k];
				for (int j = 0; j < D1; j++) { x += pi[j] * h1[j]; y += pq[j] * h1[j]; }
				a[c][k] = x; b[c][k] = y;
			}
			std::memmove(i[c].data(), i[c].data() + 2 * m, (tot - 2 * m) * 4); std::memmove(q[c].data(), q[c].data() + 2 * m, (tot - 2 * m) * 4);
		}
		ph = (ph + n) % 40; hist = tot - 2 * m; peak = pk / 8192;
		ci.resize(LC - 1 + m); cq.resize(LC - 1 + m); float *oi = ci.data() + LC - 1, *oq = cq.data() + LC - 1;
		if (nant == 1) { std::copy(a[0].begin(), a[0].end(), oi); std::copy(b[0].begin(), b[0].end(), oq); }
		else for (size_t s = 0; s < m; s += 2048) mrc(s, std::min(m, s + 2048), oi, oq);
		di.resize(m + 1); dq.resize(m + 1); di[0] = li; dq[0] = lq;
		if (narrow) for (size_t k = 0; k < m; k++) {
			float x = 0, y = 0; for (int j = 0; j < LC; j++) { x += ci[k + j] * hc[j]; y += cq[k + j] * hc[j]; }
			di[k + 1] = x; dq[k + 1] = y;
		} else { std::copy(ci.begin() + LC / 2, ci.begin() + LC / 2 + m, di.begin() + 1); std::copy(cq.begin() + LC / 2, cq.begin() + LC / 2 + m, dq.begin() + 1); }
		std::memmove(ci.data(), ci.data() + m, (LC - 1) * 4); std::memmove(cq.data(), cq.data() + m, (LC - 1) * 4);
		if (m) { float e = 0; for (size_t k = 1; k <= m; k++) e += di[k] * di[k] + dq[k] * dq[k]; power = e / m; }
		li = di[m]; lq = dq[m];
		f.resize(L1 - 1 + m); const float sc = FS / 2 / M_PI / 1e6;
		for (size_t k = 0; k < m; k++)
			f[L1 - 1 + k] = sc * atan2f_fast(dq[k + 1] * di[k] - di[k + 1] * dq[k], di[k + 1] * di[k] + dq[k + 1] * dq[k]);
		size_t o = v.size(); v.resize(o + m); vw.resize(o + m);
		for (size_t k = 0; k < m; k++) {
			float x = 0, y = 0; for (int j = 0; j < L1; j++) { x += f[k + j] * h2[j]; y += f[k + j] * h3[j]; }
			v[o + k] = x; vw[o + k] = y;
		}
		std::memmove(f.data(), f.data() + m, (L1 - 1) * 4);
		if (deemph) {   // CCIR 405, 525 lines: zero 0.875 MHz, pole 0.187 MHz
			const double K = 2 * FS, w1 = 2 * M_PI * .187e6, w2 = 2 * M_PI * .875e6;
			const float a0 = 1 + K / w1, b0 = (1 + K / w2) / a0, b1 = (1 - K / w2) / a0, a1 = (1 - K / w1) / a0;
			for (size_t k = o; k < o + m; k++) { float x = v[k]; y1 = b0 * x + b1 * x1 - a1 * y1; x1 = x; v[k] = y1; }
			vw = v;
		}
	}
	// combining two antennas: principal eigenvector of the covariance (best signal to noise when both paths are equally noisy)
	void mrc(size_t s, size_t e, float *oi, float *oq) {
		float p0 = 0, p1 = 0, xr = 0, xi = 0; const float *a0 = a[0].data(), *b0 = b[0].data(), *a1 = a[1].data(), *b1 = b[1].data();
		for (size_t k = s; k < e; k++) {
			p0 += a0[k] * a0[k] + b0[k] * b0[k]; p1 += a1[k] * a1[k] + b1[k] * b1[k];
			xr += a0[k] * a1[k] + b0[k] * b1[k]; xi += b0[k] * a1[k] - a0[k] * b1[k];      // x0 * conj(x1)
		}
		const float n = 1.f / (e - s), g = .3f; float c[4] = {p0 * n, p1 * n, xr * n, xi * n}; for (int k = 0; k < 4; k++) R[k] += g * (c[k] - R[k]);
		float d = (R[0] - R[1]) / 2, l = d + std::sqrt(d * d + R[2] * R[2] + R[3] * R[3]), u[4];   // vector (l, conj(r)); y = conj(u) . x
		if (d >= 0) { u[0] = l; u[1] = 0; u[2] = R[2]; u[3] = R[3]; }                        // weights: x0*l + x1*r
		else { float t = l - 2 * d; u[0] = R[2]; u[1] = -R[3]; u[2] = t; u[3] = 0; }          // x0*conj(r) + x1*t
		float nn = 1 / std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2] + u[3] * u[3] + 1e-12f);
		// keep the previous block's common phase: a phase jump would click
		float pr = u[0] * w[0] + u[1] * w[1] + u[2] * w[2] + u[3] * w[3], pj = u[1] * w[0] - u[0] * w[1] + u[3] * w[2] - u[2] * w[3], pn = 1 / std::sqrt(pr * pr + pj * pj + 1e-12f);
		pr *= pn; pj *= -pn; float t[4] = {(u[0] * pr - u[1] * pj) * nn, (u[0] * pj + u[1] * pr) * nn, (u[2] * pr - u[3] * pj) * nn, (u[2] * pj + u[3] * pr) * nn};
		for (size_t k = s; k < e; k++) {
			float z = (k - s) * n, r0 = w[0] + (t[0] - w[0]) * z, j0 = w[1] + (t[1] - w[1]) * z, r1 = w[2] + (t[2] - w[2]) * z, j1 = w[3] + (t[3] - w[3]) * z;
			oi[k] = a0[k] * r0 - b0[k] * j0 + a1[k] * r1 - b1[k] * j1; oq[k] = a0[k] * j0 + b0[k] * r0 + a1[k] * j1 + b1[k] * r1;
		}
		std::copy(t, t + 4, w); st.ant = w[0] * w[0] + w[1] * w[1];
	}
};

static std::vector<uint8_t> encode(const uint32_t *px, int h, int quality) {
	jpeg_compress_struct c; jpeg_error_mgr e; c.err = jpeg_std_error(&e); jpeg_create_compress(&c);
	unsigned char *buf = nullptr; unsigned long len = 0; jpeg_mem_dest(&c, &buf, &len);
	c.image_width = W; c.image_height = h; c.input_components = 4; c.in_color_space = JCS_EXT_BGRX;
	jpeg_set_defaults(&c); jpeg_set_quality(&c, quality, TRUE); c.dct_method = JDCT_FASTEST; jpeg_start_compress(&c, TRUE);
	while (c.next_scanline < c.image_height) { JSAMPROW r = (JSAMPROW)&px[c.next_scanline * W]; jpeg_write_scanlines(&c, &r, 1); }
	jpeg_finish_compress(&c); jpeg_destroy_compress(&c);
	std::vector<uint8_t> o(buf, buf + len); free(buf); return o;
}
static std::atomic<uint64_t> cur_id{0};
static std::atomic<int> jpgq{80};                 // picture quality for the phone: lower while its network can't keep up
static void publish(const std::vector<uint32_t> &g, int h) {
	auto f = std::make_shared<Frame>(); f->jpg = encode(g.data(), h, jpgq);
	{ std::lock_guard<std::mutex> l(fm); f->id = cur ? cur->id + 1 : 1; cur = f; cur_id = f->id; }
	fc.notify_all();
}
static inline uint32_t half(uint32_t a, uint32_t b) { return (a & b) + (((a ^ b) & 0xfefefeu) >> 1); }
static void publish_field(const uint32_t *rgb, int act, bool shift) {
	std::vector<uint32_t> g(W * act);
	for (int r = 0; r < act; r++) {
		int r2 = std::clamp(shift ? r - 1 : r + 1, 0, act - 1);
		for (int x = 0; x < W; x++) { uint32_t a = rgb[r * W + x]; g[r * W + x] = half(a, half(a, rgb[r2 * W + x])); }
	}
	publish(g, act);
}


struct Sync {
	std::vector<float> v, vw; double p = 0, T = 1271.1, T0 = 1271.1; float tip = 0, blank = 0, noise = 0;
	bool locked = false, shift = false, col = false; int firstlow = 0, bad = 0, line = -100, lowrun = 0, act = 240, nfields = 0, since = 0, vmiss = 99, expect[2] = {262, 263}; double t0 = now();
	std::vector<uint8_t> pic = std::vector<uint8_t>(W * 288); std::vector<uint32_t> rgb = std::vector<uint32_t>(W * 288);
	std::vector<float> old[2];                    // previous field of the same parity: Y, U, V
	static constexpr int SY = 94;                 // 4,7 us
	static constexpr int NEED = 40 * 1290;
	static constexpr int CN = 1400, AV = 130; float av[AV] = {};
	float tc[CN], ts[CN], zr[2][CN], zi[2][CN]; int zc = 0; bool zok = false;   // colour subcarrier; chroma of this line and the one before
	double WC = 0; bool pal = false; float sw = 1, swq = 0;                    // PAL: sign of V on this line, and how sure we are of it
	float Br = 0, Bi = 0, Bp = 0; double df = 0; long lastb = 0;               // burst, its mean power, frequency error per line

	void standard(bool p) { pal = p; WC = 2 * M_PI * (p ? 4433618.75 : 3579545.4545) / FS; swq = 0; for (int k = 0; k < CN; k++) { tc[k] = std::cos(WC * k); ts[k] = -std::sin(WC * k); } }
	Sync() { standard(false); for (auto &o : old) o.assign(W * 288 * 3, 0.f); }
	float mean(size_t a, int n) const { float s = 0; for (int k = 0; k < n; k++) s += v[a + k]; return s / n; }
	void drop(size_t n) { v.erase(v.begin(), v.begin() + n); vw.erase(vw.begin(), vw.begin() + n); }
	void reset() { v.clear(); vw.clear(); locked = false; p = 0; st.lock = 0; }
	// The signal jumped: samples are missing (the card stops for 3 ms when its gain changes), or the camera started over. The levels
	// and the line length still hold, but not where lines and fields begin. Until the next field the screen keeps what it has.
	int njump = 0, seen = 0; double at = 0; bool quick = false;
	void jump() {
		line = -100; lowrun = 0; since = 201; vmiss = 99; seen = 0; zok = false; Br = Bi = Bp = 0; col = false; quick = !pal; njump++;
		std::lock_guard<std::mutex> l(scr.m); const int n = act / STRIP + (act % STRIP != 0); scr.seq += (n - scr.seq % n) % n;   // the count stays in step with the fields
	}
	void missing() {                               // too noisy to find one sync pulse: start from nothing, that takes 40 lines
		v.clear(); vw.clear(); if (locked) jump();
		if (!locked || noise >= .12f * (blank - tip)) { locked = false; p = 0; } else { p = lastb = 100; bad = 3; }
	}
	bool find() {                                  // lines without sync where it should be: is it in the same other place three times in a row?
		const float mid = (tip + blank) / 2; const long b = lround(p); double e = -1;
		for (long k = b - 45, low = 0; k < b + 1400; k++) {
			if (v[k] < mid) { low++; continue; }
			if (low > 70 && low < 125 && k - low > b - 45) { e = k - low - p; break; }
			low = 0;
		}
		if (e < 0) { seen = 0; return false; }
		double d = e - at; d -= T * std::round(d / T); seen = seen && std::fabs(d) < 6 ? seen + 1 : 1; at = e;
		if (seen < 3) return false;
		if (e > T / 2 && p + e - T > 60) e -= T;
		p += e; bad = 0; jump(); return true;
	}
	void acquire() {
		const int N = 36 * 1290;
		double c[2]; int lag[2] = {1271, 1280};
		double m = mean(0, N), e = 1e-9;
		for (int k = 0; k < N; k += 2) e += (v[k] - m) * (v[k] - m);
		for (int j = 0; j < 2; j++) { c[j] = 0; for (int k = 0; k < N; k += 2) c[j] += (v[k] - m) * (v[k + lag[j]] - m); }
		int j = c[1] > c[0];
		if (c[j] / e < .12) { drop(N); return; }
		standard(j); T0 = T = j ? 1280 : 1271.1; act = j ? 288 : 240; expect[0] = j ? 312 : 262; expect[1] = expect[0] + 1; int Ti = lag[j];
		std::vector<float> fold(Ti, 0.f);          // average 32 lines, then find the lowest 4.7 us
		for (int l = 0; l < 32; l++) { size_t b = size_t(l * T); for (int k = 0; k < Ti; k++) fold[k] += v[b + k] / 32; }
		float s = 0, best = 1e9; int at = 0;
		for (int k = 0; k < SY; k++) s += fold[k];
		for (int k = 0; k < Ti; k++) { if (s < best) { best = s; at = k; } s += fold[(k + SY) % Ti] - fold[k]; }
		tip = best / SY; blank = 0; for (int k = 0; k < 40; k++) blank += fold[(at + 128 + k) % Ti] / 40;
		if (blank - tip < .15f) { drop(N); return; }
		p = at < 100 ? at + T : at; locked = true; bad = 0; line = -100; lowrun = 0; since = 201; vmiss = 99; noise = 0; Br = Bi = Bp = 0; df = 0; col = false; lastb = lround(p);
	}
	void burst(long b, bool upd) {                 // phase relative to the line start; it turns by a known angle from line to line
		double r = WC * (b - lastb) + df; lastb = b; float c = std::cos(r), s = std::sin(r), x = Br * c - Bi * s; Bi = Br * s + Bi * c; Br = x; swq = -swq; sw = pal && swq < 0 ? -1 : 1;
		if (!upd) return;
		float mr = 0, mi = 0; for (int k = 112; k < 157; k++) { mr += vw[b + k] * tc[k]; mi += vw[b + k] * ts[k]; }
		mr *= 2.f / 45; mi *= 2.f / 45;
		if (quick) { quick = false; if (mr * mr + mi * mi > .0016f * (blank - tip) * (blank - tip)) { Br = mr; Bi = mi; Bp = mr * mr + mi * mi; } }
		float e = std::atan2(mi * Br - mr * Bi, mr * Br + mi * Bi); df = std::clamp(df + .002 * e * (Bp > 0 ? 1 : 0), -.15, .15);
		Br += .08f * (mr - Br); Bi += .08f * (mi - Bi); Bp += .02f * (mr * mr + mi * mi - Bp);
		float A = std::sqrt(Br * Br + Bi * Bi), coh = A / std::sqrt(Bp + 1e-9f);
		if (pal) {                                // the burst swings 45 degrees to either side of -U, and tells the sign of V
			coh *= 1.414f; swq += .1f * (std::clamp((mr * Bi - mi * Br) / (A * A + 1e-9f), -1.f, 1.f) - swq); sw = swq < 0 ? -1 : 1;
		}
		col = colour && !deemph && A > .04f * (blank - tip) && coh > (col ? (pal ? .36f : .45f) : (pal ? .55f : .65f));
	}
	void render(long b) {
		float ire = std::max(.05f, blank - tip) / (pal ? 42.86f : 40), k255 = 2.55f / ire, Y[W], U[W], V[W]; const float *src = &v[b]; float yy[CN];
		if (col) {
			// chroma: mix to zero, two windows (about 2 and 3 subcarrier periods), average with the line before
			const int A = 170, N = 1300; float mr[CN], mi[CN], a1[CN], b1[CN]; float n = 1 / std::sqrt(Br * Br + Bi * Bi), cr = Br * n, ci = Bi * n, g = 2 * (pal ? 15.15f : 20) * ire * n; const int w1 = pal ? 4 : 5, w2 = pal ? 6 : 8;
			g = std::min(g, 2 * 4.f); const float fade = std::clamp((float(st.snr) - 6) / 8, 0.f, 1.f);
			for (int k = A; k < N; k++) { float x = vw[b + k] * tc[k], y = vw[b + k] * ts[k]; mr[k] = x; mi[k] = y; }
			for (int k = A + 5; k < N - 5; k++) { float x = 0, y = 0; for (int j = -w1; j <= w1; j++) { x += mr[k + j]; y += mi[k + j]; } a1[k] = x / (2 * w1 + 1); b1[k] = y / (2 * w1 + 1); }
			float *zR = zr[zc], *zI = zi[zc], *oR = zr[!zc], *oI = zi[!zc];
			for (int k = A + 13; k < N - 13; k++) { float x = 0, y = 0; for (int j = -w2; j <= w2; j++) { x += a1[k + j]; y += b1[k + j]; } x /= 2 * w2 + 1; y /= 2 * w2 + 1; zR[k] = x * cr + y * ci; zI[k] = (y * cr - x * ci) * sw; }
			float cu[CN], cv[CN];
			for (int k = A + 13; k < N - 13; k++) {
				float x = zok ? (zR[k] + oR[k]) / 2 : zR[k], y = zok ? (zI[k] + oI[k]) / 2 : zI[k];
				float ys = y * sw, qr = x * cr - ys * ci, qi = x * ci + ys * cr; yy[k] = vw[b + k] - 2 * (qr * tc[k] + qi * ts[k]);   // brightness without the subcarrier
				cu[k] = -x * g; cv[k] = -y * g;                                                                    // the burst sits at -U
			}
			zc = !zc; zok = true; if (st.snr > 24) src = yy;                                                 // narrower brightness when noisy
			for (int x = 0; x < W; x++) { double t = p - b + (10.2e-6 + x * 51.5e-6 / W) * FS; int i = std::clamp(int(t), A + 13, N - 15); U[x] = cu[i] * k255 * fade; V[x] = cv[i] * k255 * fade; }
		} else { zok = false; for (int x = 0; x < W; x++) U[x] = V[x] = 0; }
		for (int x = 0; x < W; x++) { double t = p - b + (10.2e-6 + x * 51.5e-6 / W) * FS; int i = int(t); float f = t - i; Y[x] = (src[i] * (1 - f) + src[i + 1] * f - blank) * k255; }
		float sg = noise * k255; float *oy = &old[shift][line * W * 3], *ou = oy + W, *ov = ou + W;
		if (denoise && !ai_on && sg > 5) {                     // weak signal: average over time where nothing moves
			float d[W]; for (int x = 0; x < W; x++) d[x] = Y[x] - oy[x];
			for (int x = 0; x < W; x++) {
				float e = 0; for (int j = -4; j <= 4; j++) e += d[std::clamp(x + j, 0, W - 1)];
				float a = std::clamp(std::fabs(e) / 9 / sg, .25f, 1.f); Y[x] = oy[x] + a * d[x]; U[x] = ou[x] + a * (U[x] - ou[x]); V[x] = ov[x] + a * (V[x] - ov[x]);
			}
		}
		std::copy(Y, Y + W, oy); std::copy(U, U + W, ou); std::copy(V, V + W, ov);
		uint8_t *o = &pic[line * W]; uint32_t *c = &rgb[line * W];
		for (int x = 0; x < W; x++) {
			int R = std::clamp(Y[x] + 1.14f * V[x], 0.f, 255.f), G = std::clamp(Y[x] - .395f * U[x] - .581f * V[x], 0.f, 255.f), B = std::clamp(Y[x] + 2.032f * U[x], 0.f, 255.f);
			o[x] = std::clamp(Y[x], 0.f, 255.f); c[x] = 0xff000000u | R << 16 | G << 8 | B;
		}
	}
	void one() {                                  // one line, starting at p
		float mid = (tip + blank) / 2, amp = blank - tip; long b = lround(p); bool hit = false; double err = 0;
		if (noise < .12f * amp) {
			for (long k = b - 45; k < b + 45; k++)
				if (v[k] >= mid && v[k + 1] < mid && mean(k + 6, 30) < mid) { err = k + (v[k] - mid) / (v[k] - v[k + 1]) - p; hit = true; break; }
			if (hit) { p += .2 * err; T = std::clamp(T + .002 * err, T0 * .997, T0 * 1.003); }
			for (int k = 0; k < AV; k++) av[k] = v[b - 45 + k];
		} else {                                      // noise: the same edge, but on a waveform averaged over a few lines
			for (int k = 0; k < AV; k++) av[k] += .15f * (v[b - 45 + k] - av[k]);
			for (int k = 0; k < 90 && !hit; k++) if (av[k] >= mid && av[k + 1] < mid) {
				float m = 0; for (int j = 6; j < 36; j++) m += av[k + j]; if (m / 30 >= mid - .2f * amp) continue;
				err = k - 45 + (av[k] - mid) / (av[k] - av[k + 1]) - (p - b); hit = true;
			}
			if (hit) { p += .06 * err; T = std::clamp(T + .0004 * err, T0 * .999, T0 * 1.001); }
		}
		bad = hit ? std::max(0, bad - 2) : bad + 1;
		if (!hit && bad > 2 && noise < .12f * amp && find()) return;
		if (hit) seen = 0;
		b = std::max(0L, lround(p)); int low = 0; for (int k = 0; k < 1270; k += 5) low += v[b + k] < mid;
		bool broad = low > 254 * .3; since++;   // .3: every other field starts its pulses half way through a line
		if (!broad && hit) {
			float m = mean(b + 25, 50), q = 0; for (int k = 0; k < 50; k++) q += (v[b + 25 + k] - m) * (v[b + 25 + k] - m);
			tip += .03f * (m - tip); blank += .03f * (mean(b + 128, 40) - blank); noise += .02f * (std::sqrt(q / 49) - noise);
			st.snr = 20 * std::log10(2.5 * std::max(blank - tip, 1e-3f) / (noise + 1e-4));   // in pure noise the tip can end up above: never the logarithm of nothing
		}
		burst(b, hit && !broad && line >= -9 && line < act);
		lowrun = broad ? lowrun + 1 : 0; if (lowrun == 1) firstlow = low;
		int ex = expect[shift];
		if (lowrun == 3 && (vmiss > 8 ? since > 200 : std::abs(since - ex) < 5)) {   // first picture line: 17 after the pulses, 21 in PAL
			st.lines = since; line = pal ? -20 : -16; since = 0; shift = firstlow > 254 * .65; vmiss = vmiss > 8 ? 8 : 0;
		} else if (vmiss <= 8 && since == ex + 5) { line = pal ? -15 : -11; since = 5; shift = !shift; vmiss++; }   // lost in noise: keep counting
		else if (line > -100) line++;
		if (line >= 0 && line < act) {
			render(b); const uint32_t *o = &rgb[line * W]; bool show, sm = wholepic;
			{
				std::lock_guard<std::mutex> l(scr.m); scr.h = 2 * act; int y = 2 * line + shift;
				std::memcpy(&scr.px[y * W], o, W * 4);
				if (y) for (int x = 0; x < W; x++) scr.px[(y - 1) * W + x] = line ? half(o[x], o[x - W]) : o[x];
				if (line % STRIP == STRIP - 1 || line == act - 1) scr.seq++;
				show = sm ? line == act - 1 : line % DS == DS - 1;
				if (show) { scr.held = sm; scr.shift = shift; if (sm) { scr.whole = scr.px; scr.fields++; } scr.draw++; scr.t = arrive - (v.size() - p) / FS; }
			}
			if (show) scr.c.notify_all();
			if (line % STRIP == STRIP - 1) {
				scr.c.notify_all();
			}
			if (line == act - 1) {
				if (viewers) {                          // browser: fields nudged a quarter line each way to line them up
					publish_field(rgb.data(), act, shift);
				}
				if (rec.on) rec.push(scr.px.data(), 2 * act);     // only this thread writes here
				nfields++; line = -100;
			}
		}
		p += T;
		if (bad > 400 || since > 900) { locked = false; st.lock = 0; }
	}
	void feed() {
		for (;;) {
			if (!locked) { if (v.size() < NEED + 1300) break; acquire(); if (!locked) continue; }
			while (locked && p + 1500 < v.size()) one();
			st.lock = locked; st.col = locked && col;
			size_t cut = p > 200 ? size_t(p) - 100 : 0; cut = std::min(cut, v.size());
			drop(cut); p -= cut; lastb -= cut;
			if (locked) break;
		}
		double t = now(); if (t - t0 > 1) { st.fps = nfields / (t - t0); nfields = 0; t0 = t; }
	}
};

// (lna, lpf, digital); with two antennas the samples come before the digital gain
static const int GAINS[][3] = {{4, 8, 12}, {4, 4, 12}, {3, 4, 12}, {2, 4, 6}, {1, 2, 6}, {0, 2, 0}, {0, 0, 0}, {0, 9, 0}, {0, 9, -12}};
static constexpr int NG = 9;

static bool fileoff = false;                    // the recording has the offset too
// A goggle's DVR file (720x480, one field per frame, stretched to full height) instead of a card: gives back the fields and shows them in time
static std::string play; static double play_from = 0; static std::atomic<int> want_seek{0}; static std::atomic<bool> split{false};
static int playback() {
	std::string q = "'"; for (char c : play) q += c == '\'' ? std::string("'\\''") : std::string(1, c);
	q += "'"; double at = play_from; const int H = 480; std::vector<uint32_t> f(W * H), px(W * H), old(W * H); std::vector<uint8_t> y(W * 240), y0(W * 240); double score = 0; float snr = 30;
	while (!quit && !halt) {
		char ss[40]; snprintf(ss, sizeof ss, " -ss %.2f -i ", std::max(0., at)); FILE *p = popen(("'" + Rec::ffmpeg() + "' -nostdin -loglevel error" + ss + q + " -an -vf crop=iw*0.967:ih,scale=640:480:flags=bicubic -pix_fmt bgra -f rawvideo -").c_str(), "r"); if (!p) return 1;
		uint64_t n = 0; double t0 = now(), tl = t0; int cnt = 0;
		while (!quit && !halt && !want_seek && fread(f.data(), 4, f.size(), p) == f.size()) {
			for (int l = 0; l < 240; l++) for (int x = 0; x < W; x++) { uint32_t c = half(f[2 * l * W + x], f[(2 * l + 1) * W + x]) | 0xff000000u; old[l * W + x] = c; y[l * W + x] = (77 * (c >> 16 & 255) + 150 * (c >> 8 & 255) + 29 * (c & 255)) >> 8; }
			// which fields carry the odd lines? they look half a line higher: compare with the field before, moved half a line up and down
			if (n) { long up = 0, dn = 0; for (int l = 20; l < 220; l += 3) for (int x = 40; x < 600; x += 3) { int a = 2 * y[l * W + x], b = y0[l * W + x]; up += std::abs(a - b - y0[(l + 1) * W + x]); dn += std::abs(a - b - y0[(l - 1) * W + x]); } score = .97 * score + (n & 1 ? 1 : -1) * double(up - dn) / (up + dn + 1); }
			bool inter = std::fabs(score) > .15, shift = inter && ((n & 1) != (score > 0));
			std::swap(y, y0);
			// noise: the quietest fifth of the blocks
			if (n % 6 == 0) { std::vector<float> e; for (int l = 8; l < 232; l += 8) for (int b = 16; b < 608; b += 16) { float s = 0; for (int j = 0; j < 8; j += 2) for (int x = 0; x < 16; x++) { const uint8_t *z = &y0[(l + j) * W + b + x]; float d = z[-4] - 2 * z[0] + z[4]; s += d * d; } e.push_back(s / 64 / 6); } std::nth_element(e.begin(), e.begin() + e.size() / 5, e.end()); snr += .2f * (std::clamp(20 * std::log10(255 / std::sqrt(e[e.size() / 5] + .3f)), 8.f, 40.f) - snr); }
			for (int l = 0; l < 240; l++) { int r = 2 * l + shift; std::copy_n(&old[l * W], W, &px[r * W]); if (r) for (int x = 0; x < W; x++) px[(r - 1) * W + x] = l ? half(old[l * W + x], old[(l - 1) * W + x]) | 0xff000000u : old[x]; }
			double w = t0 + n / 60. - now(); if (w > 0) usleep(w * 1e6); else if (w < -.5) t0 = now() - n / 60.;
			{ std::lock_guard<std::mutex> l(scr.m); scr.h = H; scr.px.resize(W * 576); std::copy(px.begin(), px.end(), scr.px.begin()); scr.held = wholepic; scr.shift = shift; if (scr.held) { scr.whole = scr.px; scr.fields++; } scr.seq++; scr.draw++; scr.t = now(); }
			scr.c.notify_all(); if (viewers) publish_field(old.data(), 240, shift); st.lock = 1; st.col = 1; st.snr = snr; st.lines = 262; n++; cnt++; if (now() - tl > 1) { st.fps = cnt / (now() - tl); if (getenv("PLAYLOG")) printf("%.0f s: noise %.0f dB, field order %.2f, %.1f fields/s\n", at + n / 60., snr, score, (double)st.fps); tl = now(); cnt = 0; }
		}
		pclose(p); at += n / 60.; if (int s = want_seek.exchange(0)) at = std::max(0., at + s); else break;
		score = 0;
	}
	return 0;
}

// For testing the delay meter: a made-up picture that shows this window's flashes, echo_ms later, by a camera that exposes for echo_exp ms
static double echo_ms = 0, echo_exp = 0; static bool want_nice = false;
static int echo() {
	const double field = 1001 / 60000., row = field / 262.5; double t0 = now(); std::vector<uint32_t> px(W * 480, 0xff000000u);
	for (uint64_t n = 0; !quit && !halt; n++) for (int l = 0; l < 240; l += 8) {
		double due = t0 + n * field + (l + 8) * row, w = due - now(); if (w > 0) usleep(w * 1e6); else if (w < -.5) t0 = now() - n * field;
		int c = 0; double part = 1; { std::lock_guard<std::mutex> g(lat.m); for (double f : lat.flips) c += f < due - echo_ms / 1e3; for (double f : lat.flips) if (double a = (due - echo_ms / 1e3 - f) / (echo_exp / 1e3 + 1e-9); a > 0 && a < 1) part = a; } bool shift = n & 1, last = l + 8 >= 240, show;
		for (int k = l; k < l + 8; k++) for (int y = std::max(0, 2 * k + shift - 1); y <= 2 * k + shift; y++) for (int x = 0; x < W; x++) { int v = 50 + 140 * (c & 1 ? part : c ? 1 - part : 0) + ((x / 32 + y / 32) & 1) * 14 + rand() % 7; px[y * W + x] = 0xff000000u | v << 16 | v << 8 | v; }
		{ std::lock_guard<std::mutex> g(scr.m); scr.h = 480; int a = std::max(0, 2 * l + shift - 1), b = 2 * (l + 7) + shift + 1; std::copy(&px[a * W], &px[0] + b * W, &scr.px[a * W]); show = !wholepic || last; if (show) { scr.held = wholepic; scr.shift = shift; if (scr.held) { scr.whole = scr.px; scr.fields++; } scr.seq++; scr.draw++; scr.t = now(); } }
		if (show) scr.c.notify_all();
		st.lock = 1; st.snr = 30; st.lines = 262;
	}
	return 0;
}

// For testing the search: a made-up band. WIFI_FPV_AIR=5917:a.bin:0,5800:b.bin:-30 (MHz, a file from tools/testsignal.py, dB).
// Like the card: 40 MHz around the tuned channel, what lies outside folded over and 30 dB weaker, the sensitivity in steps
struct Air {
	struct Tx { int mhz; float amp; std::vector<uint32_t> iq; }; std::vector<Tx> tx; std::vector<float> noise; size_t at = 0; double next = 0;
	Air() {
		const char *e = getenv("WIFI_FPV_AIR"); if (!e) return;
		std::istringstream l(e); std::string s; while (std::getline(l, s, ',')) { size_t a = s.find(':'), b = s.rfind(':'); if (a == b) continue; std::ifstream f(s.substr(a + 1, b - a - 1), std::ios::binary); std::string d(std::istreambuf_iterator<char>(f), {}); Tx t{atoi(s.c_str()), std::pow(10.f, (float)atof(s.c_str() + b + 1) / 20), {}}; t.iq.resize(d.size() / 160 * 40); memcpy(t.iq.data(), d.data(), t.iq.size() * 4); if (!t.iq.empty()) tx.push_back(std::move(t)); }
		noise.resize(1 << 18); for (auto &x : noise) x = (rand() + rand() + rand() - 1.5f * RAND_MAX) / RAND_MAX * 2;
	}
	ssize_t take(uint32_t *o, int mhz, int g) {                         // 1.6 ms of it
		const int N = 65520; static std::vector<float> I(N), Q(N); const float gain = std::pow(10.f, -g * 5.2f / 20), hiss = 6 + 40 * gain; size_t r = rand() % (noise.size() - 2 * N);
		for (int k = 0; k < N; k++) { I[k] = noise[r + k] * hiss; Q[k] = noise[r + N + k] * hiss; }
		for (auto &t : tx) {
			int f = t.mhz - (mhz - off); if (std::abs(f) > 60) continue;
			float c[40], s[40], a = t.amp * gain * (std::abs(f) > 20 ? .03f : 1) * 2.5f; for (int k = 0; k < 40; k++) { c[k] = a * std::cos(2 * M_PI * f * k / 40); s[k] = a * std::sin(2 * M_PI * f * k / 40); }
			size_t p = at % t.iq.size(); for (int k = 0; k < N; k++) { uint32_t w = t.iq[p]; if (++p == t.iq.size()) p = 0; float x = int32_t(w << 2) >> 18, y = int32_t(w << 18) >> 18; int z = (at + k) % 40; I[k] += x * c[z] - y * s[z]; Q[k] += x * s[z] + y * c[z]; }
		}
		for (int k = 0; k < N; k++) o[k] = (uint32_t(int(std::clamp(I[k], -8191.f, 8191.f))) & 0x3fff) << 16 | (uint32_t(int(std::clamp(Q[k], -8191.f, 8191.f))) & 0x3fff);
		at += N; next = std::max(next, now() - .05) + N / FS; double w = next - now(); if (w > 0) usleep(w * 1e6); return N * 4;
	}
};

static int radio(const std::string &file) {
	if (!play.empty()) return playback();
	if (echo_ms > 0) return echo();
	if (!file.empty() && !fileoff) off = 0;
	if (!file.empty()) want_scan = false;
	static Air air; const bool sim = !air.tx.empty() && file.empty(); if (sim) nant = 1;
	Demod d; Sync s; std::vector<uint32_t> buf(CHUNK / 4); int fd, g = 3, sent = -1; bool live = file.empty(), fixed = false, dead = false;    // fixed: a card whose sensitivity we can't set (MT7925)
	fd = open(sim ? "/dev/null" : live ? "/dev/mt7921_sdr" : file.c_str(), O_RDONLY); auto ioctl = [sim](int f, unsigned long q, auto... a) { return sim ? 0 : ::ioctl(f, q, a...); };
	if (fd < 0) { perror(live ? "/dev/mt7921_sdr" : file.c_str()); return 1; }
	auto setgain = [&] { if (fixed || g == sent) return; mt7921_sdr_gain x{1, (__u32)GAINS[g][0], (__u32)GAINS[g][1], GAINS[g][2]}; if (ioctl(fd, MT7921_SDR_GAIN, &x)) { if (errno == EOPNOTSUPP) fixed = true; else perror("GAIN"); } else sent = g; st.gain = g; };
	int mhz = want_mhz; st.mhz = mhz;
	if (live) {
		__u32 ch = nant == 2 ? 2 : 0; if (ioctl(fd, MT7921_SDR_CHAIN, &ch)) { perror("second antenna unavailable, using one"); nant = 1; }
		setgain(); mt7921_sdr_start x{40, (__u32)(mhz - off)};
		if (ioctl(fd, MT7921_SDR_START, &x)) { perror("START"); close(fd); return 1; }
	}
	__u32 piece = 0; auto broke = [&] { __u32 b; if (!live || ioctl(fd, MT7921_SDR_BREAKS, &b) || b == piece || sim) return false; piece = b; return true; };   // samples missing before the last read
	int tuned = mhz; auto take = [&](size_t bytes) -> ssize_t {             // never waits longer than 2 s: now and then the card's program hangs, and a plain read() would wait for ever
		if (sim) return air.take(buf.data(), tuned, g);
		if (live) { pollfd p{fd, POLLIN, 0}; for (int k = 0; poll(&p, 1, 100) <= 0; k++) { if (quit || halt) { errno = EINTR; return -1; } if (k >= 20) { dead = true; errno = ETIMEDOUT; return -1; } } }
		return read(fd, buf.data(), bytes);
	};
	auto go = [&](int m) {                        // retune and throw away old samples
		__u64 hz = __u64(m - off) * 1000000; tuned = m; setgain();
		if (ioctl(fd, MT7921_SDR_TUNE, &hz)) {      // the MT7925's driver can't do it while the samples keep coming
			mt7921_sdr_start x{40, (__u32)(m - off)}; if (ioctl(fd, MT7921_SDR_STOP) && ioctl(fd, MT7921_SDR_STOP)) { perror("STOP"); dead = true; return false; }
			while (read(fd, buf.data(), CHUNK) > 0) {}
			if (ioctl(fd, MT7921_SDR_START, &x)) { perror("START"); dead = true; return false; }
		}
		if (!sim) { double t = now() + .004; ssize_t n; do n = take(CHUNK); while (n > 0 && (now() < t || n == (ssize_t)CHUNK)); }
		d.narrow = false; s.reset(); return !dead;
	};
	auto scan = [&] {                             // low sensitivity first (transmitter close by), then high, for those further away
		const int NC = NSCAN, np2 = fixed ? 1 : 2; const int *CH = SCANCH; int back = mhz; std::vector<Heard> all; scan_found = 0; auto go_on = [&] { return !quit && !halt && !scan_stop && !dead; };
		auto show = [&](std::vector<Heard> l) { std::lock_guard<std::mutex> g(onair.m); onair.list = std::move(l); onair.ver++; }; show({});
		for (int pass = 0; pass < np2 && go_on(); pass++) { const auto near = tell_apart(all); for (int k = 0; k < NC && go_on(); k++) {
			scan_pct = 100 * (pass * NC + k) / (np2 * NC); if (std::any_of(near.begin(), near.end(), [&](auto &q) { return std::abs(q.mhz - CH[k]) < 28; })) continue;
			g = pass || fixed ? 0 : 5; if (!go(CH[k])) break;
			st.mhz = CH[k]; d.narrow = true; double pw = 0, t1 = now() + .14; int np = 0, lk = 0; bool got = false;
			while (now() < t1 && go_on()) {
				ssize_t n = take(CHUNK); if (n <= 0) break;
				d.run(buf.data(), n / 4, s.v, s.vw); s.feed(); if (!got) { pw += d.power; np++; } lk = s.locked ? lk + 1 : 0;
				if (!got && lk >= 3 && now() > t1 - .02) { got = true; t1 += .09; }          // a picture: stay for a few more fields, so all of it is this one
			}
			if (np) scan_pow[k] = 10 * std::log10(pw / np + 1e-3) - (pass ? 26 : 0);                    // rough step between the two sensitivities
			if (!np || lk < 3 || s.bad > 20 || scan_stop) continue;
			Heard q; q.mhz = CH[k]; q.pw = pw / np * (pass ? std::pow(10, -2.6) : 1); q.o = std::fabs(s.blank + .75 * (s.blank - s.tip)); q.snr = st.snr;      // mid-video should land on 0
			{ std::lock_guard<std::mutex> l(scr.m); q.px = std::make_shared<std::vector<uint32_t>>(scr.px.begin(), scr.px.begin() + W * scr.h); q.h = scr.h; }
			printf("search: %d MHz, %.0f dB, power %.0f dB, %.1f MHz off centre\n", q.mhz, q.snr, 10 * std::log10(q.pw + 1e-3), q.o); all.push_back(q); auto l = tell_apart(all); std::sort(l.begin(), l.end(), [](auto &a, auto &b) { return a.mhz < b.mhz; }); show(l);
		} }
		auto l = tell_apart(all); for (auto &q : l) printf("on air: %d MHz, %.0f dB\n", q.mhz, q.snr); fflush(stdout);
		if (scan_stop.exchange(false)) { mhz = want_mhz; } else { mhz = l.empty() ? back : l[0].mhz; scan_found = l.empty() ? 0 : mhz; want_mhz = mhz; }
		show(l); st.mhz = mhz; g = 3; if (!dead) go(mhz); scan_pct = -1;
	};
	double tgain = now(), pk = 0, busy = 0, tl = now(), next = now(); int full = 0, npk = 0, lowp = 0, nmiss = 0;
	while (!quit && !halt && !dead) {
		if (live && want_mhz != mhz) {
			mhz = want_mhz; g = 3; if (!go(mhz)) break;
			st.mhz = mhz; s.reset(); pk = 0; tgain = now();
		}
		if (want_scan.exchange(false)) { if (live) scan(); else scan_pct = -1; pk = 0; npk = 0; tgain = now(); }
		ssize_t n = take(live ? CHUNK : CHUNK / 4);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) { if (live) { fprintf(stderr, dead ? "no samples for 2 s\n" : "sample stream ended\n"); break; } lseek(fd, 0, SEEK_SET); continue; }
		if (!live) { next += n / (160e6 * nant); double w = next - now(); if (w > 0) usleep(w * 1e6); }
		full = n == (ssize_t)CHUNK ? full + 1 : 0;
		if (full > 6) { st.skipped++; full = 0; while (take(CHUNK) == (ssize_t)CHUNK) {} s.reset(); continue; }   // catch up
		if (broke() && s.locked) { s.missing(); nmiss++; }
		double a = now(); arrive = a; d.run(buf.data(), n / 4, s.v, s.vw); s.feed();
		d.narrow = !autobw || !s.locked ? false : d.narrow ? st.snr < 30 : st.snr < 26; st.narrow = d.narrow; busy += now() - a;
		pk += d.peak; npk++;
		double t = now();
		if (t - tgain > .25 && npk) {               // slow gain control with hysteresis
			double m = pk / npk; st.peak = m; pk = 0; npk = 0; tgain = t;
			lowp = m < .12 ? lowp + 1 : 0;
			if (live && !fixed && m > .7 && g < NG - 1) { g++; setgain(); }
			else if (live && !fixed && lowp > 2 && g > 0) { g--; lowp = 0; setgain(); }
		}
		if (want_rec.exchange(false)) rec.toggle(scr.h);
		if (t - tl > 1 && s.njump) { printf("picture: the signal jumped %d times, %d of them samples missing from the card\n", s.njump, nmiss); fflush(stdout); s.njump = nmiss = 0; }
		if (t - tl > 1) { st.load = busy / (t - tl); busy = 0; tl = t; }
	}
	if (live && !dead) ioctl(fd, MT7921_SDR_STOP);
	close(fd); return quit || halt ? 0 : 1;
}

static const char PAGE[] = R"(<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1,viewport-fit=cover">
<meta name=theme-color content="#0e0f11"><title>Wi-Fi FPV</title><style>@font-face{font-family:B;src:url(/font);font-weight:600}
html,body{margin:0;height:100%;background:#000;color:#f5f6f7;font:600 17px B,sans-serif;overflow:hidden}body{display:flex;flex-direction:column}
#v{flex:1;min-height:0;display:flex;justify-content:center;align-items:center;container-type:size}canvas{width:min(100cqw,133.33cqh);aspect-ratio:4/3}
#b{display:flex;gap:8px;padding:10px max(12px,env(safe-area-inset-left)) max(10px,env(safe-area-inset-bottom));align-items:center;flex-wrap:wrap;background:#0e0f11;color:#a6a8ad}
select,button{font:inherit;min-height:44px;border:0;border-radius:22px;padding:0 18px;background:#242529;color:#f5f6f7}select{background:#f5f6f7;color:#111113}
:focus-visible{outline:2px solid #fff;outline-offset:2px}#r.on{background:#c92a20;color:#fff}#s{margin-left:auto}#w{position:fixed;inset:0;display:none}:fullscreen #b{display:none}</style>
<div id=v><canvas id=k width=640 height=480 role=img aria-label="Live video"></canvas></div><div id=b><select id=c aria-label=Channel></select><button id=f>Full screen</button><button id=r>Record</button><button id=d>Delay</button><span id=s></span></div><div id=w></div>
<script>const B={A:[5865,5845,5825,5805,5785,5765,5745,5725],B:[5733,5752,5771,5790,5809,5828,5847,5866],E:[5705,5685,5665,5645,5885,5905,5925,5945],F:[5740,5760,5780,5800,5820,5840,5860,5880],R:[5658,5695,5732,5769,5806,5843,5880,5917]};
const $=i=>document.getElementById(i),c=$('c'),s=$('s'),g=$('k').getContext('2d',{alpha:false,desynchronized:true});let drawn=0;
for(const b in B){const o=document.createElement('optgroup');o.label='Band '+b;B[b].forEach((m,k)=>o.append(new Option(b+(k+1)+'  '+m+' MHz',m)));c.append(o)}
c.onchange=()=>fetch('/tune?mhz='+c.value,{method:'POST'});$('r').onclick=()=>fetch('/rec',{method:'POST'});
const full=async()=>{try{if(document.fullscreenElement)await document.exitFullscreen();else{await document.documentElement.requestFullscreen({navigationUI:'hide'});await screen.orientation.lock('landscape')}}catch(e){}};$('f').onclick=full;$('v').ondblclick=full;
const awake=async()=>{try{await navigator.wakeLock.request('screen')}catch(e){}};awake();document.onvisibilitychange=()=>{if(!document.hidden)awake()};
// Delay meter: this screen flashes, the drone's camera watches it, and we look for the change in the picture that comes back
let lat=null,note='',noteT=0;const m=document.createElement('canvas');m.width=4;m.height=12;const mg=m.getContext('2d',{willReadFrequently:true});
const look=b=>{mg.drawImage(b,b.width/4,0,b.width/2,b.height,0,0,4,12);const p=mg.getImageData(0,0,4,12).data,y=[],t=performance.now();for(let r=0;r<12;r++){let a=0;for(let x=0;x<4;x++){const o=(r*4+x)*4;a+=(77*p[o]+150*p[o+1]+29*p[o+2])/1024}y.push(a)}if(lat)lat.s.push([t,y])};
const result=(fl,s)=>{let best=null,bc=0;for(let r=0;r<12;r++){const d=[];let c=0,n=0;for(let f=1;f+1<fl.length;f++){const lv=t=>{const v=s.filter(q=>q[0]>t-100&&q[0]<=t).map(q=>q[1][r]);return v.length?v.reduce((a,b)=>a+b)/v.length:NaN},a=lv(fl[f]),b=lv(fl[f+1]);
if(isNaN(a+b))continue;c+=Math.abs(b-a);n++;if(Math.abs(b-a)<12)continue;const h=s.find(q=>q[0]>fl[f]&&(q[1][r]-a)/(b-a)>.5);if(h)d.push(h[0]-fl[f])}if(n&&d.length>=5&&c/n>bc){bc=c/n;d.sort((a,b)=>a-b);best=[d[d.length>>1],d[Math.floor(d.length/10)],d.length]}}return best};
$('d').onclick=()=>{if(lat)return;const L=lat={s:[],f:[]},t0=performance.now();let at=t0+1000,white=false;const w=$('w');w.style.background='#000';w.style.display='block';
const tick=t=>{t=performance.now();if(t>t0+13000||L.stop){lat=null;w.style.display='none';const q=L.stop?null:result(L.f,L.s);note=L.stop?'':q?'Delay '+q[0].toFixed(0)+' ms, fastest '+q[1].toFixed(0)+' ms':'Couldn\u2019t measure. Hold the camera close to this screen.';noteT=t+15000;s.textContent=note;return}
if(t>at){white=!white;w.style.background=white?'#fff':'#000';L.f.push(t);at=t+650+100*Math.random()}requestAnimationFrame(tick)};requestAnimationFrame(tick);w.onclick=()=>L.stop=true};
function go(){const w=new WebSocket('ws://'+location.host+'/ws');w.binaryType='arraybuffer';
let next=null,busy=false;const ack=()=>{if(w.readyState==1)w.send(new Uint8Array([1]))};
w.onmessage=async e=>{if(next)ack();next=e.data;if(busy)return;busy=true;while(next){const d=next;next=null;const id=new DataView(d).getUint32(0);
try{const b=await createImageBitmap(new Blob([new Uint8Array(d,4)],{type:'image/jpeg'}));if(id>drawn||drawn-id>1e6){g.drawImage(b,0,0,640,480);drawn=id;if(lat)look(b)}b.close()}catch(x){}ack()}busy=false};
w.onclose=()=>{drawn=0;setTimeout(go,700)}}go();
setInterval(async()=>{try{const r=await(await fetch('/status')).json();if(document.activeElement!==c&&c.value!=r.mhz){const o=[...c.options].filter(o=>o.value==r.mhz).pop();if(o)o.selected=true}$('r').className=r.rec?'on':'';$('r').textContent=r.rec?'Stop recording':'Record';
if(performance.now()>noteT)s.textContent=r.lock?r.snr.toFixed(0)+' dB, '+r.remote_ms.toFixed(0)+' ms behind':'No signal'}catch(e){s.textContent='Not connected'}},1000)</script></html>)";

static std::string sha1b64(const std::string &in) {     // only for the WebSocket handshake
	uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0}; std::string m = in + '\x80'; while (m.size() % 64 != 56) m += '\0';
	uint64_t bits = in.size() * 8; for (int k = 7; k >= 0; k--) m += char(bits >> (8 * k));
	auto rol = [](uint32_t x, int n) { return x << n | x >> (32 - n); };
	for (size_t o = 0; o < m.size(); o += 64) {
		uint32_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
		for (int k = 0; k < 16; k++) w[k] = (uint8_t)m[o + 4 * k] << 24 | (uint8_t)m[o + 4 * k + 1] << 16 | (uint8_t)m[o + 4 * k + 2] << 8 | (uint8_t)m[o + 4 * k + 3];
		for (int k = 16; k < 80; k++) w[k] = rol(w[k - 3] ^ w[k - 8] ^ w[k - 14] ^ w[k - 16], 1);
		for (int k = 0; k < 80; k++) {
			uint32_t f = k < 20 ? ((b & c) | (~b & d)) + 0x5A827999 : k < 40 ? (b ^ c ^ d) + 0x6ED9EBA1 : k < 60 ? ((b & c) | (b & d) | (c & d)) + 0x8F1BBCDC : (b ^ c ^ d) + 0xCA62C1D6;
			uint32_t t = rol(a, 5) + f + e + w[k]; e = d; d = c; c = rol(b, 30); b = a; a = t;
		}
		h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
	}
	uint8_t g[21] = {}; for (int k = 0; k < 20; k++) g[k] = h[k / 4] >> (24 - 8 * (k % 4));
	static const char *A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; std::string o;
	for (int k = 0; k < 21; k += 3) { uint32_t v = g[k] << 16 | g[k + 1] << 8 | g[k + 2]; for (int j = 3; j >= 0; j--) o += A[v >> (6 * j) & 63]; }
	o.back() = '='; return o;
}
static std::string header(const std::string &r, const char *name) {
	size_t a = 0, n = strlen(name);
	while ((a = r.find("\r\n", a)) != std::string::npos) { a += 2; if (!strncasecmp(r.c_str() + a, name, n) && r[a + n] == ':') { size_t b = r.find_first_not_of(' ', a + n + 1); return r.substr(b, r.find("\r\n", b) - b); } }
	return "";
}

static bool sendall(int c, const void *p, size_t n) {
	auto b = (const char *)p;
	while (n) { ssize_t k = send(c, b, n, MSG_NOSIGNAL); if (k <= 0) return false; b += k; n -= k; }
	return true;
}
// Only the newest field is sent, and only so many are on their way at once. How many: more while answers come back as fast as
// they can, fewer as soon as they start to queue up. When even two are too many for the network, the pictures get smaller
static std::atomic<bool> lan_on{false};
static bool gone(int c) {                        // a network viewer after sharing was turned off
	sockaddr_in a{}; socklen_t n = sizeof a; return !lan_on && !getpeername(c, (sockaddr *)&a, &n) && (ntohl(a.sin_addr.s_addr) >> 24) != 127;
}
static void stream(int c) {
	std::atomic<int> flight{0}; std::atomic<bool> dead{false}; std::mutex tm; std::deque<double> sent; std::atomic<int> room{3};
	std::thread rd([&] {
		uint8_t b[512]; size_t have = 0; double win = 3, best = 1e4, late = 0, cutt = 0, upt = now(), win0 = 3; int got = 0; uint64_t made0 = cur_id;
		while (!quit && !dead) {
			pollfd p{c, POLLIN, 0}; if (poll(&p, 1, 300) <= 0) continue;
			ssize_t n = recv(c, b + have, sizeof b - have, 0); if (n <= 0) break;
			have += n; size_t o = 0; bool end = false;
			while (have - o >= 6) {                  // clients only send short masked frames
				size_t len = b[o + 1] & 127; if (len > 125 || !(b[o + 1] & 128) || (b[o] & 15) == 8) { end = true; break; }
				if (have - o < 6 + len) break;
				if ((b[o] & 15) == 2) { std::lock_guard<std::mutex> l(tm); if (!sent.empty()) {
					double t = now(), d = (t - sent.front()) * 1e3; bool full = flight >= room; remote_ms = remote_ms + .05 * (d - remote_ms); sent.pop_front(); flight--;
					best = std::min(best + .02, d); late += .2 * (d - best - late);
					if (late > 20 && t - cutt > .15) { cutt = t; win = std::max(2., win * .8); }
					else if (late < 8 && full) win = std::min(10., win + .5 / win);
					got++; if (t - upt > .5) {            // twice a second: does it get every field?
						uint64_t made = cur_id; double part = made > made0 ? double(got) / (made - made0) : 1;
						if (part < .9 && win <= win0 + .2) jpgq = std::max(30, jpgq - 8); else if (part > .96 && late < 12) jpgq = std::min(80, jpgq + 1);
						upt = t; got = 0; made0 = made; win0 = win; }
					room = (int)win; } }
				o += 6 + len;
			}
			if (end) break;
			memmove(b, b + o, have - o); have -= o; fc.notify_all();
		}
		dead = true; fc.notify_all();
	});
	uint64_t last = 0; viewers++; double tack = now();
	while (!quit && !dead) {
		std::shared_ptr<Frame> f;
		{ std::unique_lock<std::mutex> l(fm); fc.wait_for(l, std::chrono::milliseconds(200), [&] { return quit || dead || (flight < room && cur && cur->id != last); }); if (flight < room) { tack = now(); f = cur; } }
		if (now() - tack > 10 || gone(c)) break;     // viewer went away
		if (!f || f->id == last) continue;
		last = f->id; size_t n = f->jpg.size() + 4; std::string m; m += '\x82'; int big = n > 65535; m += char(big ? 127 : 126); for (int k = big ? 7 : 1; k >= 0; k--) m += char(uint64_t(n) >> (8 * k));
		for (int k = 3; k >= 0; k--) m += char(last >> (8 * k));
		m.append(f->jpg.begin(), f->jpg.end()); { std::lock_guard<std::mutex> l(tm); sent.push_back(now()); flight++; }
		if (!sendall(c, m.data(), m.size())) break;
	}
	dead = true; viewers--; shutdown(c, SHUT_RDWR); rd.join();
}
static std::atomic<int> clients{0};
static void client(int c) {
	char rq[2048]; ssize_t n = recv(c, rq, sizeof(rq) - 1, 0); rq[std::max<ssize_t>(n, 0)] = 0; std::string r(rq);
	auto reply = [&](const char *type, const std::string &b, const char *code = "200 OK") {
		std::string h = std::string("HTTP/1.1 ") + code + "\r\nContent-Type: " + type + "\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: " + std::to_string(b.size()) + "\r\n\r\n" + b;
		sendall(c, h.data(), h.size()); };
	std::string org = header(r, "Origin"), host = header(r, "Host");
	if (gone(c)) {}
	else if (!org.empty() && org != "http://" + host) reply("text/plain", "wrong origin", "403 Forbidden");
	else if (!r.rfind("GET /ws ", 0) && !header(r, "Sec-WebSocket-Key").empty()) {
		int one = 1, sb = 65536; setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one); setsockopt(c, SOL_SOCKET, SO_SNDBUF, &sb, sizeof sb);
		std::string h = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + sha1b64(header(r, "Sec-WebSocket-Key") + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11") + "\r\n\r\n";
		if (sendall(c, h.data(), h.size())) stream(c);
	} else if (!r.rfind("POST /scan ", 0)) { scan_pct = 0; want_scan = true; reply("text/plain", "ok"); }
	else if (!r.rfind("POST /rec ", 0)) { want_rec = true; reply("text/plain", "ok"); }
	else if (!r.rfind("GET / ", 0)) reply("text/html; charset=utf-8", PAGE);
	else if (!r.rfind("GET /font ", 0)) { std::ifstream f(exedir() + "/fonts/Figtree-Bold.ttf", std::ios::binary); reply("font/ttf", std::string(std::istreambuf_iterator<char>(f), {})); }
	else if (!r.rfind("GET /status", 0)) {
		char b[600]; snprintf(b, sizeof b, "{\"mhz\":%d,\"lock\":%d,\"fps\":%.1f,\"peak\":%.2f,\"load\":%.2f,\"gain\":%d,\"lines\":%d,\"skipped\":%llu,\"snr\":%.1f,\"ant\":%.2f,\"colour\":%d,\"narrow\":%d,\"sw_ms\":%.2f,\"remote_ms\":%.1f,\"rec\":%d,\"scan\":%d,\"found\":%d,\"viewers\":%d}", (int)st.mhz, (int)st.lock, (double)st.fps, (double)st.peak, (double)st.load, (int)st.gain, (int)st.lines, (unsigned long long)st.skipped, (double)st.snr, nant == 2 ? (double)st.ant : 1., (int)st.col, (int)st.narrow, (double)swms, (double)remote_ms, (int)rec.on, (int)scan_pct, (int)scan_found, (int)viewers);
		reply("application/json", b);
	} else if (!r.rfind("POST /tune?mhz=", 0)) {
		int m = atoi(r.c_str() + 15); if (m >= 5170 && m <= 5945) { want_mhz = m; reply("text/plain", "ok"); } else reply("text/plain", "5170-5945 only", "400 Bad Request");
	} else if (!r.rfind("GET /frame.jpg", 0)) {
		viewers++; usleep(100000); viewers--;
		std::shared_ptr<Frame> f; { std::lock_guard<std::mutex> l(fm); f = cur; }
		if (f) reply("image/jpeg", std::string(f->jpg.begin(), f->jpg.end())); else reply("text/plain", "no picture", "503 Service Unavailable");
	} else if (!r.rfind("GET /video", 0)) {
		int one = 1, sb = 65536; setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one); setsockopt(c, SOL_SOCKET, SO_SNDBUF, &sb, sizeof sb);
		std::string h = "HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=f\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n--f\r\n";
		bool ok = sendall(c, h.data(), h.size()); uint64_t last = 0; viewers++;
		while (ok && !quit) {
			std::shared_ptr<Frame> f;
			{ std::unique_lock<std::mutex> l(fm); fc.wait_for(l, std::chrono::milliseconds(500), [&] { return quit || (cur && cur->id != last); }); f = cur; }
			if (!f || f->id == last) continue;
			last = f->id;                             // a slow viewer skips fields instead of falling behind
			std::string m = "Content-Type: image/jpeg\r\nContent-Length: " + std::to_string(f->jpg.size()) + "\r\n\r\n";
			m.append(f->jpg.begin(), f->jpg.end()); m += "\r\n--f\r\n"; ok = sendall(c, m.data(), m.size());
		}
		viewers--;
	} else reply("text/plain", "not found", "404 Not Found");
	close(c); clients--;
}

// Listening sockets: one for this computer, one more on the home network address while sharing is on
static int serve(uint32_t addr, int port) {
	int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0), one = 1; setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	sockaddr_in ad{}; ad.sin_family = AF_INET; ad.sin_port = htons(port); ad.sin_addr.s_addr = addr;
	if (bind(s, (sockaddr *)&ad, sizeof ad) || listen(s, 8)) { close(s); return -1; }
	std::thread([s] {
		for (;;) {
			int c = accept4(s, nullptr, nullptr, SOCK_CLOEXEC); if (c < 0) { if (errno == EINTR || errno == ECONNABORTED) continue; break; }
			if (clients >= 12) { close(c); continue; }
			timeval tv{5, 0}; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv); clients++; std::thread(client, c).detach();
		}
		close(s);
	}).detach();
	return s;
}
static int lan_fd = -1;
static bool lan_open(const std::string &ip, int port) { lan_fd = serve(inet_addr(ip.c_str()), port); lan_on = lan_fd >= 0; return lan_on; }
static void lan_close() { lan_on = false; if (lan_fd >= 0) shutdown(lan_fd, SHUT_RDWR); lan_fd = -1; }

// Is there a newer version? Asks GitHub for one small file; says nothing when offline
static bool updates = true;
static std::mutex newer_m; static std::string newer;
static void check_update() {
	std::thread([] {
		char b[32] = ""; FILE *f = popen("curl -fsS -m 8 https://raw.githubusercontent.com/corki1337/wifi-fpv/main/VERSION 2>/dev/null", "r"); if (!f) return;
		if (!fgets(b, sizeof b, f)) b[0] = 0;
		pclose(f);
		int n[3], o[3]; if (sscanf(b, "%d.%d.%d", n, n + 1, n + 2) != 3 || sscanf(VERSION, "%d.%d.%d", o, o + 1, o + 2) != 3) return;
		if (std::lexicographical_compare(o, o + 3, n, n + 3)) { std::lock_guard<std::mutex> l(newer_m); newer = std::to_string(n[0]) + "." + std::to_string(n[1]) + "." + std::to_string(n[2]); }
	}).detach();
}

#include "spectate.h"
#include "ui.h"

static int selftest() {                               // a known 63 ms delay, fields every 16.7 ms, noise
	std::vector<double> f; std::vector<Sample> s; for (int k = 0; k < 20; k++) f.push_back(1 + k * .6 + .1 * (rand() / (double)RAND_MAX));
	for (int n = 0; n < 60 * 14; n++) for (int k = 0; k < 6; k++) {
		double t = n / 59.94 + k * .0025; int c = 0; for (double x : f) c += x < t - .063 + .0083;   // a sample sees the state 55..71 ms ago
		s.push_back({t, k, (c & 1 ? 180.f : 40.f) + rand() % 11}); }
	auto [ms, n] = latency(f, s); auto [m2, n2] = latency(f, std::vector<Sample>(s.size(), Sample{1, 0, 100}));
	printf("delay meter: %.1f ms from %d samples (expected about 63); without flashes: %d\n", ms, n, n2); int bad = motiontest(); return bad || !(ms > 55 && ms < 72 && n > 10 && n2 == 0);
}

int main(int ac, char **av) {
	std::string file, helper; bool lan = false, win = true, autostart = false; std::string dump; int port = 8090;
	for (int k = 1; k < ac; k++) {
		std::string a = av[k]; bool more = k + 1 < ac;
		if (a == "--file" && more) file = av[++k]; else if (a == "--mhz" && more) { want_mhz = atoi(av[++k]); mhz_given = true; } else if (a == "--helper" && more) helper = av[++k]; else if (a == "--start") autostart = true; else if (a == "--port" && more) port = atoi(av[++k]);
		else if (a == "--lan") lan = true; else if (a == "--no-window") win = false; else if (a == "--ant" && more) nant = av[++k][0] == '1' ? 1 : 2; else if (a == "--strip" && more) DS = std::clamp(atoi(av[++k]), 1, 40); else if (a == "--off" && more) { off = std::clamp(atoi(av[++k]), -12, 12); fileoff = true; } else if (a == "--recdir" && more) recdir = av[++k]; else if (a == "--mono") colour = false; else if (a == "--no-denoise") denoise = false; else if (a == "--spectate") want_nice = true; else if (a == "--echo" && more) { sscanf(av[++k], "%lf,%lf", &echo_ms, &echo_exp); file = "echo"; autostart = true; } else if (a == "--play" && more) { play = av[++k]; file = "play"; autostart = true; if (!strchr("/", play[0])) { char d[4096]; if (getcwd(d, sizeof d)) play = std::string(d) + "/" + play; } } else if (a == "--from" && more) play_from = atof(av[++k]); else if (a == "--split") split = true; else if (a == "--ai" && more) ai_size = av[++k]; else if (a == "--test-hz" && more) testhz = atof(av[++k]); else if (a == "--wide") autobw = false; else if (a == "--dump" && more) dump = av[++k]; else if (a == "--selftest") return selftest(); else if (a == "--deemph") deemph = true; else if (a == "--no-update-check") updates = false; else if (a == "--version") { puts(VERSION); return 0; }
		else { fprintf(stderr, "wifi-fpv [--version] [--no-update-check] [--start] [--mhz 5917] [--file iq.bin] [--port 8090] [--ant 1|2] [--no-window [--lan]] [--mono] [--no-denoise] [--spectate] [--ai auto|lite|full|off] [--wide] [--deemph]\n"); return 2; }
	}
	if (want_mhz < 5170 || want_mhz > 5945) { fprintf(stderr, "5170-5945 MHz only\n"); return 2; }
	signal(SIGPIPE, SIG_IGN); struct sigaction sa{}; sa.sa_handler = [](int) { quit = true; }; sigaction(SIGINT, &sa, nullptr); sigaction(SIGTERM, &sa, nullptr); sigaction(SIGHUP, &sa, nullptr);
	bool ui = win && dump.empty(); if (lan) lan_on = true; for (auto &p : scan_pow) p = -200;
	if (serve(htonl(lan && !ui ? INADDR_ANY : INADDR_LOOPBACK), port) < 0) { fprintf(stderr, "Port %d is taken. Is another copy running?\n", port); return 1; }
	if (ui) {
		static Ui u; int r = u.run(file, exedir(), helper.empty() ? exedir() + "/helper" : helper, port, autostart);
		quit = true; fc.notify_all(); usleep(100000); _exit(r);
	}
	printf("http://localhost:%d   (Ctrl+C to stop)\n", port); fflush(stdout);
	int r = 0; std::thread rt([&] { r = radio(file); quit = true; });
	if (!dump.empty()) {                              // for tests: 12 full pictures in a row
		sleep(1); uint64_t q = 0;
		for (int k = 0; k < 12 && !quit;) {
			std::unique_lock<std::mutex> l(scr.m); scr.c.wait_for(l, std::chrono::milliseconds(100), [&] { return scr.seq != q; }); if (scr.seq == q) continue;
			q = scr.seq; if (q % (scr.h / 2 / STRIP + (scr.h / 2 % STRIP != 0))) continue;
			std::ofstream o(dump + "/" + std::to_string(100 + k++) + ".ppm", std::ios::binary); o << "P6 " << W << " " << scr.h << " 255\n"; for (int j = 0; j < W * scr.h; j++) { uint32_t c = scr.px[j]; char b[3] = {char(c >> 16), char(c >> 8), char(c)}; o.write(b, 3); }
		}
		quit = true;
	}
	rt.join(); rec.finish(); fc.notify_all(); usleep(100000); _exit(r);
}
