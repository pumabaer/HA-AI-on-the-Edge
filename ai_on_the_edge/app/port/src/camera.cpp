// Replaces the camera driver of the ESP32: pictures come from the RTSP stream of a Tapo camera.
//
// The rest of the firmware sees an OV5640 sensor with 2592x1944 pixels. The camera picture is fitted into this area,
// so the zoom settings of the web interface select a region of the camera picture as they do with the real sensor.
//
// ffmpeg only runs while pictures are requested, and stops after IDLE_SECONDS.
#include "esp_camera.h"
#include "ClassControllCamera.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <jpeglib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

extern char **environ;
static const char *TAG = "TAPO";
static const int SENSOR_W = 2592, SENSOR_H = 1944;
static const int IDLE_SECONDS = 15;
static const int FRAME_TIMEOUT_SECONDS = 20;

using Clock = std::chrono::steady_clock;
struct Frame {
    int w = 0, h = 0;
    std::vector<uint8_t> rgb;
};

// ---------- picture source ----------
static std::mutex srcMutex;
static std::condition_variable srcCv;
static std::shared_ptr<Frame> latest;
static uint64_t latestNr = 0;
static Clock::time_point lastRequest;
static bool running = false;

static std::string env(const char *name)
{
    const char *v = getenv(name);
    return v ? v : "";
}

static std::string percent_encode(const std::string &s)
{
    std::string out;
    char buf[4];
    for (unsigned char ch : s) {
        if (isalnum(ch) || strchr("-._~", ch)) {
            out += ch;
        }
        else {
            snprintf(buf, sizeof(buf), "%%%02X", ch);
            out += buf;
        }
    }
    return out;
}

static std::string camera_url()
{
    std::string url = env("CAMERA_URL"), host = env("CAMERA_HOST"), user = env("CAMERA_USER"), stream = env("CAMERA_STREAM");
    if (!url.empty())
        return url;
    if (host.empty())
        return "";
    if (host.find(':') == std::string::npos)
        host += ":554";
    std::string cred = user.empty() ? "" : percent_encode(user) + ":" + percent_encode(env("CAMERA_PASSWORD")) + "@";
    return "rtsp://" + cred + host + "/" + (stream.empty() ? "stream1" : stream);
}

// Buffered reader with timeout on the ffmpeg pipe
struct Pipe {
    int fd;
    std::vector<uint8_t> buf;
    size_t pos = 0;
    bool fill(int timeoutMs)
    {
        struct pollfd p = {fd, POLLIN, 0};
        if (poll(&p, 1, timeoutMs) <= 0)
            return false;
        buf.resize(1 << 20);
        ssize_t n = read(fd, buf.data(), buf.size());
        buf.resize(n > 0 ? n : 0);
        pos = 0;
        return n > 0;
    }
    bool get(uint8_t *dst, size_t len, int timeoutMs)
    {
        while (len) {
            if (pos == buf.size() && !fill(timeoutMs))
                return false;
            size_t n = std::min(len, buf.size() - pos);
            memcpy(dst, buf.data() + pos, n);
            pos += n;
            dst += n;
            len -= n;
        }
        return true;
    }
    // Reads one whitespace separated token of the PPM header
    bool token(std::string &t, int timeoutMs)
    {
        t.clear();
        uint8_t ch;
        while (get(&ch, 1, timeoutMs)) {
            if (isspace(ch)) {
                if (!t.empty())
                    return true;
            }
            else {
                t += ch;
                if (t.size() > 10)
                    return false;
            }
        }
        return false;
    }
};

static std::string redact(std::string s, const std::string &url)
{
    size_t start = url.find("://"), at = url.rfind('@');
    if (start != std::string::npos && at != std::string::npos && at > start) {
        std::string cred = url.substr(start + 3, at - start - 3);
        for (size_t p; (p = s.find(cred)) != std::string::npos;)
            s.replace(p, cred.size(), "***");
    }
    return s;
}

static void capture_thread(std::string url)
{
    int out[2], err[2];
    if (pipe2(out, O_CLOEXEC) != 0 || pipe2(err, O_CLOEXEC) != 0) {
        std::lock_guard<std::mutex> lock(srcMutex);
        running = false;
        srcCv.notify_all();
        return;
    }

    std::vector<std::string> args = {"ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error"};
    if (url.rfind("rtsp://", 0) == 0 || url.rfind("rtsps://", 0) == 0)
        args.insert(args.end(), {"-rtsp_transport", "tcp", "-timeout", "10000000", "-allowed_media_types", "video"});
    args.insert(args.end(), {"-fflags", "nobuffer", "-i", url, "-an", "-sn", "-vf", "fps=2", "-pix_fmt", "rgb24",
                             "-f", "image2pipe", "-c:v", "ppm", "pipe:1"});
    std::vector<char *> argv;
    for (auto &a : args)
        argv.push_back(&a[0]);
    argv.push_back(nullptr);

    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, out[1], 1);
    posix_spawn_file_actions_adddup2(&fa, err[1], 2);
    pid_t pid = -1;
    int rc = posix_spawnp(&pid, "ffmpeg", &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    close(out[1]);
    close(err[1]);

    // Last error message of ffmpeg, without credentials
    std::string errors;
    std::thread errReader([&] {
        char buf[1024];
        ssize_t n;
        while ((n = read(err[0], buf, sizeof(buf))) > 0) {
            errors.append(buf, n);
            if (errors.size() > 4000)
                errors.erase(0, errors.size() - 4000);
        }
    });

    bool gotFrame = false, idle = false;
    if (rc == 0) {
        Pipe in{out[0], {}, 0};
        while (true) {
            std::string magic, w, h, max;
            if (!in.token(magic, FRAME_TIMEOUT_SECONDS * 1000) || magic != "P6" || !in.token(w, 5000) || !in.token(h, 5000) || !in.token(max, 5000))
                break;
            auto f = std::make_shared<Frame>();
            f->w = atoi(w.c_str());
            f->h = atoi(h.c_str());
            if (f->w <= 0 || f->h <= 0 || f->w > 10000 || f->h > 10000)
                break;
            f->rgb.resize((size_t)f->w * f->h * 3);
            if (!in.get(f->rgb.data(), f->rgb.size(), 5000))
                break;
            if (!gotFrame)
                ESP_LOGD(TAG, "Receiving pictures (%dx%d)", f->w, f->h);
            gotFrame = true;
            std::lock_guard<std::mutex> lock(srcMutex);
            latest = f;
            latestNr++;
            srcCv.notify_all();
            if (Clock::now() - lastRequest > std::chrono::seconds(IDLE_SECONDS)) {
                idle = true;
                break;
            }
        }
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
    }
    close(out[0]);
    errReader.join();
    close(err[0]);
    if (!idle && !gotFrame) {
        errors = redact(errors, url);
        while (!errors.empty() && errors.back() == '\n')
            errors.pop_back();
        ESP_LOGE(TAG, "No picture from camera: %s", rc != 0 ? "ffmpeg not found" : errors.empty() ? "timeout" : errors.c_str());
    }
    std::lock_guard<std::mutex> lock(srcMutex);
    running = false;
    latest.reset();
    srcCv.notify_all();
}

// Waits for a picture that arrives after this call
static std::shared_ptr<Frame> grab()
{
    const std::string url = camera_url();
    if (url.empty()) {
        ESP_LOGE(TAG, "No camera configured. Enter address, user and password of the Tapo camera in the add-on configuration");
        return nullptr;
    }
    std::unique_lock<std::mutex> lock(srcMutex);
    const uint64_t nr = latestNr;
    const auto deadline = Clock::now() + std::chrono::seconds(FRAME_TIMEOUT_SECONDS);
    int starts = 0;
    while (latestNr == nr) {
        lastRequest = Clock::now();
        if (!running) {
            if (starts++ >= 2)
                return nullptr;
            running = true;
            std::thread(capture_thread, url).detach();
        }
        if (srcCv.wait_until(lock, deadline) == std::cv_status::timeout && latestNr == nr)
            return nullptr;
        if (latestNr == nr && !running && Clock::now() < deadline) {
            lock.unlock();
            std::this_thread::sleep_for(std::chrono::seconds(1));
            lock.lock();
        }
    }
    // A single picture source (URL of a snapshot) may already have ended
    static std::shared_ptr<Frame> keep;
    if (latest)
        keep = latest;
    return keep;
}

// ---------- virtual sensor ----------
static std::mutex sensorMutex;
static sensor_t sensor;
static struct { int x = 0, y = 0, w = SENSOR_W, h = SENSOR_H, outW = 640, outH = 480; } window;

#define SETTER(fn, field)                                    \
    static int fn(sensor_t *s, int v)                        \
    {                                                        \
        std::lock_guard<std::mutex> lock(sensorMutex);       \
        s->status.field = v;                                 \
        return 0;                                            \
    }
SETTER(set_contrast, contrast)
SETTER(set_brightness, brightness)
SETTER(set_saturation, saturation)
SETTER(set_sharpness, sharpness)
SETTER(set_denoise, denoise)
SETTER(set_quality, quality)
SETTER(set_colorbar, colorbar)
SETTER(set_whitebal, awb)
SETTER(set_gain_ctrl, agc)
SETTER(set_exposure_ctrl, aec)
SETTER(set_hmirror, hmirror)
SETTER(set_vflip, vflip)
SETTER(set_aec2, aec2)
SETTER(set_awb_gain, awb_gain)
SETTER(set_agc_gain, agc_gain)
SETTER(set_aec_value, aec_value)
SETTER(set_special_effect, special_effect)
SETTER(set_wb_mode, wb_mode)
SETTER(set_ae_level, ae_level)
SETTER(set_dcw, dcw)
SETTER(set_bpc, bpc)
SETTER(set_wpc, wpc)
SETTER(set_raw_gma, raw_gma)
SETTER(set_lenc, lenc)

static int set_gainceiling(sensor_t *s, gainceiling_t v) { s->status.gainceiling = v; return 0; }
static int set_reg(sensor_t *, int, int, int) { return 0; }
static int set_framesize(sensor_t *s, framesize_t size)
{
    std::lock_guard<std::mutex> lock(sensorMutex);
    s->status.framesize = size;
    window = {0, 0, SENSOR_W, SENSOR_H, resolution[size].width, resolution[size].height};
    return 0;
}
static int set_res_raw(sensor_t *, int startX, int startY, int endX, int endY, int, int, int, int, int outX, int outY, bool, bool)
{
    std::lock_guard<std::mutex> lock(sensorMutex);
    window = {startX, startY, (endX - startX + 1) & ~1, (endY - startY + 1) & ~1, outX, outY};
    return 0;
}

esp_err_t esp_camera_init(const camera_config_t *config)
{
    memset(&sensor, 0, sizeof(sensor));
    sensor.id.PID = OV5640_PID;
    sensor.status.quality = config->jpeg_quality;
#define USE(fn) sensor.fn = fn
    USE(set_contrast); USE(set_brightness); USE(set_saturation); USE(set_sharpness); USE(set_denoise); USE(set_quality);
    USE(set_colorbar); USE(set_whitebal); USE(set_gain_ctrl); USE(set_exposure_ctrl); USE(set_hmirror); USE(set_vflip);
    USE(set_aec2); USE(set_awb_gain); USE(set_agc_gain); USE(set_aec_value); USE(set_special_effect); USE(set_wb_mode);
    USE(set_ae_level); USE(set_dcw); USE(set_bpc); USE(set_wpc); USE(set_raw_gma); USE(set_lenc); USE(set_gainceiling);
    USE(set_reg); USE(set_framesize); USE(set_res_raw);
    set_framesize(&sensor, config->frame_size);
    return ESP_OK;
}
esp_err_t esp_camera_deinit(void) { return ESP_OK; }
void esp_camera_return_all(void) {}
sensor_t *esp_camera_sensor_get(void) { return &sensor; }

static uint8_t clamp8(float v) { return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)(v + 0.5f); }

// Cuts the region out of the picture and scales it: averaging when shrinking, bilinear when enlarging
static std::vector<uint8_t> scale(const Frame &f, double sx, double sy, double sw, double sh, int dw, int dh)
{
    struct Tap { int i; float w; };
    auto taps = [](double start, double len, int n, int limit) {
        std::vector<std::vector<Tap>> t(n);
        const double step = len / n, radius = std::max(1.0, step);
        for (int d = 0; d < n; d++) {
            const double center = start + (d + 0.5) * step - 0.5;
            float sum = 0;
            for (int i = (int)std::floor(center - radius) + 1; i < center + radius; i++) {
                float w = 1 - std::fabs(i - center) / radius;
                if (w <= 0)
                    continue;
                t[d].push_back({i >= 0 && i < limit ? i : -1, w}); // -1: outside of the camera picture, black
                sum += w;
            }
            for (auto &x : t[d])
                x.w /= sum;
        }
        return t;
    };
    const auto tx = taps(sx, sw, dw, f.w), ty = taps(sy, sh, dh, f.h);

    std::vector<uint8_t> out((size_t)dw * dh * 3);
    std::vector<std::vector<float>> rows(f.h); // horizontally scaled source lines, created on demand
    for (int y = 0; y < dh; y++) {
        std::vector<float> acc(dw * 3, 0.f);
        for (auto &t : ty[y]) {
            if (t.i < 0)
                continue;
            auto &row = rows[t.i];
            if (row.empty()) {
                row.assign(dw * 3, 0.f);
                const uint8_t *src = &f.rgb[(size_t)t.i * f.w * 3];
                for (int x = 0; x < dw; x++)
                    for (auto &h : tx[x])
                        if (h.i >= 0)
                            for (int c = 0; c < 3; c++)
                                row[x * 3 + c] += src[h.i * 3 + c] * h.w;
            }
            for (int i = 0; i < dw * 3; i++)
                acc[i] += row[i] * t.w;
        }
        for (int i = 0; i < dw * 3; i++)
            out[(size_t)y * dw * 3 + i] = clamp8(acc[i]);
        for (int i = 0; i < f.h && !ty[y].empty(); i++) { // free lines which are no longer needed
            if (!rows[i].empty() && i < ty[y].front().i)
                std::vector<float>().swap(rows[i]);
        }
    }
    return out;
}

// Picture settings of the sensor which can be reproduced on a finished picture
static void adjust(std::vector<uint8_t> &img, int w, int h, const camera_status_t &st)
{
    if (st.contrast || st.brightness || st.saturation) {
        const float con = std::pow(1.2f, st.contrast), bri = st.brightness * 16.f, sat = std::max(0.f, 1 + st.saturation * 0.25f);
        for (size_t i = 0; i < img.size(); i += 3) {
            const float r = img[i], g = img[i + 1], b = img[i + 2], y = 0.299f * r + 0.587f * g + 0.114f * b;
            const float ny = (y - 128) * con + 128 + bri;
            img[i] = clamp8(ny + (r - y) * sat * con);
            img[i + 1] = clamp8(ny + (g - y) * sat * con);
            img[i + 2] = clamp8(ny + (b - y) * sat * con);
        }
    }
    if (st.sharpness) { // positive: unsharp mask, negative: blur
        const float amount = st.sharpness > 0 ? st.sharpness * 0.5f : st.sharpness * 0.33f;
        const std::vector<uint8_t> src = img;
        for (int y = 1; y < h - 1; y++)
            for (int x = 1; x < w - 1; x++)
                for (int c = 0; c < 3; c++) {
                    const size_t i = ((size_t)y * w + x) * 3 + c;
                    int sum = 0;
                    for (int dy = -1; dy <= 1; dy++)
                        for (int dx = -1; dx <= 1; dx++)
                            sum += src[i + (dy * w + dx) * 3];
                    img[i] = clamp8(src[i] + (src[i] - sum / 9.f) * amount);
                }
    }
    if (st.special_effect) {
        for (size_t i = 0; i < img.size(); i += 3) {
            const float y = 0.299f * img[i] + 0.587f * img[i + 1] + 0.114f * img[i + 2];
            float r = y, g = y, b = y;
            switch (st.special_effect) {
            case 1: r = 255 - img[i]; g = 255 - img[i + 1]; b = 255 - img[i + 2]; break; // negative
            case 2: break;                                                               // grayscale
            case 3: r = y * 1.3f; g = y * 0.7f; b = y * 0.7f; break;                     // red tint
            case 4: r = y * 0.7f; g = y * 1.3f; b = y * 0.7f; break;                     // green tint
            case 5: r = y * 0.7f; g = y * 0.7f; b = y * 1.3f; break;                     // blue tint
            case 6: r = y * 1.07f; g = y * 0.94f; b = y * 0.7f; break;                   // sepia
            default: r = img[i]; g = img[i + 1]; b = img[i + 2];
            }
            img[i] = clamp8(r);
            img[i + 1] = clamp8(g);
            img[i + 2] = clamp8(b);
        }
    }
    if (st.hmirror)
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w / 2; x++)
                std::swap_ranges(&img[((size_t)y * w + x) * 3], &img[((size_t)y * w + x) * 3] + 3, &img[((size_t)y * w + w - 1 - x) * 3]);
    if (st.vflip)
        for (int y = 0; y < h / 2; y++)
            std::swap_ranges(&img[(size_t)y * w * 3], &img[(size_t)y * w * 3] + w * 3, &img[(size_t)(h - 1 - y) * w * 3]);
}

static uint8_t *encode_jpeg(std::vector<uint8_t> &img, int w, int h, int quality, size_t *len)
{
    jpeg_compress_struct c;
    jpeg_error_mgr err;
    c.err = jpeg_std_error(&err);
    jpeg_create_compress(&c);
    unsigned char *buf = nullptr;
    unsigned long size = 0;
    jpeg_mem_dest(&c, &buf, &size);
    c.image_width = w;
    c.image_height = h;
    c.input_components = 3;
    c.in_color_space = JCS_RGB;
    jpeg_set_defaults(&c);
    jpeg_set_quality(&c, quality, TRUE);
    jpeg_start_compress(&c, TRUE);
    while (c.next_scanline < c.image_height) {
        JSAMPROW row = &img[(size_t)c.next_scanline * w * 3];
        jpeg_write_scanlines(&c, &row, 1);
    }
    jpeg_finish_compress(&c);
    jpeg_destroy_compress(&c);
    *len = size;
    return buf;
}

struct FrameBuffer {
    camera_fb_t fb; // first member. The application may replace fb.buf (demo mode)
    uint8_t *own;
};

camera_fb_t *esp_camera_fb_get(void)
{
    std::shared_ptr<Frame> f;
    if (CCstatus.DemoMode) { // picture gets replaced by a file, no camera needed
        f = std::make_shared<Frame>();
        f->w = f->h = 8;
        f->rgb.assign(8 * 8 * 3, 0);
    }
    else if (!(f = grab())) {
        return nullptr;
    }

    camera_status_t st;
    decltype(window) win;
    {
        std::lock_guard<std::mutex> lock(sensorMutex);
        st = sensor.status;
        win = window;
    }

    // Camera picture centered in the sensor area, without cutting anything off
    const double k = std::max((double)f->w / SENSOR_W, (double)f->h / SENSOR_H); // camera pixels per sensor pixel
    const double offX = (f->w - SENSOR_W * k) / 2, offY = (f->h - SENSOR_H * k) / 2;
    auto img = scale(*f, offX + win.x * k, offY + win.y * k, win.w * k, win.h * k, win.outW, win.outH);
    adjust(img, win.outW, win.outH, st);

    auto *b = new FrameBuffer{};
    const int quality = std::min(95, std::max(10, 100 - st.quality * 12 / 10)); // 0..63, lower is better
    b->own = encode_jpeg(img, win.outW, win.outH, quality, &b->fb.len);
    b->fb.buf = b->own;
    b->fb.width = win.outW;
    b->fb.height = win.outH;
    b->fb.format = PIXFORMAT_JPEG;
    gettimeofday(&b->fb.timestamp, nullptr);
    return &b->fb;
}

void esp_camera_fb_return(camera_fb_t *fb)
{
    if (!fb)
        return;
    auto *b = (FrameBuffer *)fb;
    free(b->own);
    delete b;
}

// Never needed, pictures are always JPEG
bool frame2jpg(camera_fb_t *, uint8_t, uint8_t **, size_t *) { return false; }
bool frame2jpg_cb(camera_fb_t *, uint8_t, jpg_out_cb, void *) { return false; }
bool frame2bmp(camera_fb_t *, uint8_t **, size_t *) { return false; }
