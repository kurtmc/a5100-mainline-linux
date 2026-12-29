// Android's camera service for the ILCE-5100: any camera app can use it. It takes live view pictures and photos from the camera program outside Android (shared.h) and
// serves android.hardware.camera.provider.ICameraProvider/internal/0, the interface of Android 13.
//
// Streams: RGBA for the preview (Android asks for "whatever the hardware likes"), YUV 4:2:0 for apps that analyse pictures, and JPEG in full size.
#include <aidl/android/hardware/camera/common/Status.h>
#include <aidl/android/hardware/camera/device/BnCameraDevice.h>
#include <aidl/android/hardware/camera/device/BnCameraDeviceSession.h>
#include <aidl/android/hardware/camera/device/CameraBlob.h>
#include <aidl/android/hardware/camera/provider/BnCameraProvider.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/log.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <system/camera_metadata.h>
#include <system/graphics.h>
#include <unistd.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include "../picture_memory.h"
#include "colour.h"
#include "shared.h"

#define SAY(...) __android_log_print(ANDROID_LOG_INFO, "a5100-camera", __VA_ARGS__)
#define FOLDER "/dev/a5100/"

using namespace aidl::android::hardware::camera::device;
using namespace aidl::android::hardware::camera::provider;
using namespace aidl::android::hardware::camera::common;
using aidl::android::hardware::common::NativeHandle;
using aidl::android::hardware::graphics::common::BufferUsage;
using aidl::android::hardware::graphics::common::PixelFormat;
using ndk::ScopedAStatus;
template <class T> using Queue = aidl::android::hardware::common::fmq::MQDescriptor<T, aidl::android::hardware::common::fmq::SynchronizedReadWrite>;

static ScopedAStatus ok() { return ScopedAStatus::ok(); }
static ScopedAStatus refuse(Status s) { return ScopedAStatus::fromServiceSpecificError(int(s)); }
static int64_t now() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000ll + t.tv_nsec;
}

// Sizes and speeds

static const int PHOTO_WIDTH = 6000, PHOTO_HEIGHT = 4000, PHOTO_BYTES = 24 << 20;
static const int64_t FRAME_NS = 1000000000 / 15, PHOTO_NS = 10000000000;
static const struct { int width, height; } SIZES[] = {{624, 416}, {540, 360}, {480, 320}, {240, 160}};  // the photo's shape: with another one, CameraX cuts every photo and encodes it again

// Settings and properties, in Android's own form

struct Metadata {
    camera_metadata_t* m = allocate_camera_metadata(120, 4096);
    ~Metadata() { free_camera_metadata(m); }
    void put(uint32_t tag, const void* data, size_t count) {
        camera_metadata_entry_t e;
        for (int once = 0; once < 2; once++) {
            int error = find_camera_metadata_entry(m, tag, &e) ? add_camera_metadata_entry(m, tag, data, count) : update_camera_metadata_entry(m, e.index, data, count, nullptr);
            if (!error) return;
            camera_metadata_t* larger = allocate_camera_metadata(get_camera_metadata_entry_capacity(m) * 2, get_camera_metadata_data_capacity(m) * 2);
            append_camera_metadata(larger, m);
            free_camera_metadata(m);
            m = larger;
        }
        SAY("cannot set %s", get_camera_metadata_tag_name(tag));
    }
    template <class T> void set(uint32_t tag, std::initializer_list<T> values) { put(tag, values.begin(), values.size()); }
    void bytes(uint32_t tag, std::initializer_list<int> values) {
        std::vector<uint8_t> v(values.begin(), values.end());
        put(tag, v.data(), v.size());
    }
    CameraMetadata out() {
        sort_camera_metadata(m);
        size_t size = get_camera_metadata_compact_size(m);
        CameraMetadata c;
        c.metadata.resize(size);
        copy_camera_metadata(c.metadata.data(), size, m);
        return c;
    }
};

static CameraMetadata properties() {
    Metadata p;
    p.bytes(ANDROID_INFO_SUPPORTED_HARDWARE_LEVEL, {ANDROID_INFO_SUPPORTED_HARDWARE_LEVEL_LIMITED});
    p.bytes(ANDROID_REQUEST_AVAILABLE_CAPABILITIES, {ANDROID_REQUEST_AVAILABLE_CAPABILITIES_BACKWARD_COMPATIBLE});
    p.set<int32_t>(ANDROID_REQUEST_MAX_NUM_OUTPUT_STREAMS, {0, 2, 1});
    p.set<int32_t>(ANDROID_REQUEST_MAX_NUM_INPUT_STREAMS, {0});
    p.set<int32_t>(ANDROID_REQUEST_PARTIAL_RESULT_COUNT, {1});
    p.bytes(ANDROID_REQUEST_PIPELINE_MAX_DEPTH, {4});

    p.bytes(ANDROID_COLOR_CORRECTION_AVAILABLE_ABERRATION_MODES, {ANDROID_COLOR_CORRECTION_ABERRATION_MODE_OFF});
    p.bytes(ANDROID_CONTROL_AE_AVAILABLE_ANTIBANDING_MODES, {ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO});
    p.bytes(ANDROID_CONTROL_AE_AVAILABLE_MODES, {ANDROID_CONTROL_AE_MODE_ON});
    p.set<int32_t>(ANDROID_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES, {5, 15, 15, 15});
    p.set<int32_t>(ANDROID_CONTROL_AE_COMPENSATION_RANGE, {0, 0});
    p.set<camera_metadata_rational_t>(ANDROID_CONTROL_AE_COMPENSATION_STEP, {{0, 1}});
    p.bytes(ANDROID_CONTROL_AE_LOCK_AVAILABLE, {0});
    p.bytes(ANDROID_CONTROL_AF_AVAILABLE_MODES, {ANDROID_CONTROL_AF_MODE_OFF});
    p.bytes(ANDROID_CONTROL_AVAILABLE_EFFECTS, {ANDROID_CONTROL_EFFECT_MODE_OFF});
    p.bytes(ANDROID_CONTROL_AVAILABLE_MODES, {ANDROID_CONTROL_MODE_AUTO});
    p.bytes(ANDROID_CONTROL_AVAILABLE_SCENE_MODES, {ANDROID_CONTROL_SCENE_MODE_DISABLED});
    p.bytes(ANDROID_CONTROL_AVAILABLE_VIDEO_STABILIZATION_MODES, {ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF});
    p.bytes(ANDROID_CONTROL_AWB_AVAILABLE_MODES, {ANDROID_CONTROL_AWB_MODE_AUTO});
    p.bytes(ANDROID_CONTROL_AWB_LOCK_AVAILABLE, {0});
    p.set<int32_t>(ANDROID_CONTROL_MAX_REGIONS, {0, 0, 0});
    p.set<float>(ANDROID_CONTROL_ZOOM_RATIO_RANGE, {1, 1});
    p.bytes(ANDROID_EDGE_AVAILABLE_EDGE_MODES, {ANDROID_EDGE_MODE_OFF});
    p.bytes(ANDROID_FLASH_INFO_AVAILABLE, {0});
    p.bytes(ANDROID_HOT_PIXEL_AVAILABLE_HOT_PIXEL_MODES, {ANDROID_HOT_PIXEL_MODE_OFF});
    p.bytes(ANDROID_NOISE_REDUCTION_AVAILABLE_NOISE_REDUCTION_MODES, {ANDROID_NOISE_REDUCTION_MODE_OFF});
    p.set<int32_t>(ANDROID_JPEG_AVAILABLE_THUMBNAIL_SIZES, {0, 0});
    p.set<int32_t>(ANDROID_JPEG_MAX_SIZE, {PHOTO_BYTES});

    p.bytes(ANDROID_LENS_FACING, {ANDROID_LENS_FACING_BACK});
    p.set<float>(ANDROID_LENS_INFO_AVAILABLE_APERTURES, {3.5});
    p.set<float>(ANDROID_LENS_INFO_AVAILABLE_FILTER_DENSITIES, {0});
    p.set<float>(ANDROID_LENS_INFO_AVAILABLE_FOCAL_LENGTHS, {16});
    p.bytes(ANDROID_LENS_INFO_AVAILABLE_OPTICAL_STABILIZATION, {ANDROID_LENS_OPTICAL_STABILIZATION_MODE_OFF});
    p.set<float>(ANDROID_LENS_INFO_HYPERFOCAL_DISTANCE, {0});
    p.set<float>(ANDROID_LENS_INFO_MINIMUM_FOCUS_DISTANCE, {0});
    p.bytes(ANDROID_LENS_INFO_FOCUS_DISTANCE_CALIBRATION, {ANDROID_LENS_INFO_FOCUS_DISTANCE_CALIBRATION_UNCALIBRATED});

    p.set<float>(ANDROID_SCALER_AVAILABLE_MAX_DIGITAL_ZOOM, {1});
    p.bytes(ANDROID_SCALER_CROPPING_TYPE, {ANDROID_SCALER_CROPPING_TYPE_CENTER_ONLY});
    std::vector<int32_t> streams;
    std::vector<int64_t> frames, stalls;
    auto stream = [&](int format, int w, int h, int64_t frame, int64_t stall) {
        for (int v : {format, w, h, int(ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT)}) streams.push_back(v);
        for (int64_t v : {int64_t(format), int64_t(w), int64_t(h), frame}) frames.push_back(v);
        for (int64_t v : {int64_t(format), int64_t(w), int64_t(h), stall}) stalls.push_back(v);
    };
    for (int format : {HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED, HAL_PIXEL_FORMAT_YCbCr_420_888})
        for (auto& s : SIZES) stream(format, s.width, s.height, FRAME_NS, 0);
    stream(HAL_PIXEL_FORMAT_BLOB, PHOTO_WIDTH, PHOTO_HEIGHT, FRAME_NS, PHOTO_NS);
    p.put(ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, streams.data(), streams.size());
    p.put(ANDROID_SCALER_AVAILABLE_MIN_FRAME_DURATIONS, frames.data(), frames.size());
    p.put(ANDROID_SCALER_AVAILABLE_STALL_DURATIONS, stalls.data(), stalls.size());

    p.set<int32_t>(ANDROID_SENSOR_INFO_ACTIVE_ARRAY_SIZE, {0, 0, PHOTO_WIDTH, PHOTO_HEIGHT});
    p.set<int32_t>(ANDROID_SENSOR_INFO_PRE_CORRECTION_ACTIVE_ARRAY_SIZE, {0, 0, PHOTO_WIDTH, PHOTO_HEIGHT});
    p.set<int32_t>(ANDROID_SENSOR_INFO_PIXEL_ARRAY_SIZE, {PHOTO_WIDTH, PHOTO_HEIGHT});
    p.set<float>(ANDROID_SENSOR_INFO_PHYSICAL_SIZE, {23.5, 15.6});
    p.set<int64_t>(ANDROID_SENSOR_INFO_MAX_FRAME_DURATION, {1000000000});
    p.bytes(ANDROID_SENSOR_INFO_TIMESTAMP_SOURCE, {ANDROID_SENSOR_INFO_TIMESTAMP_SOURCE_UNKNOWN});
    p.set<int32_t>(ANDROID_SENSOR_AVAILABLE_TEST_PATTERN_MODES, {ANDROID_SENSOR_TEST_PATTERN_MODE_OFF});
    p.set<int32_t>(ANDROID_SENSOR_ORIENTATION, {0});
    p.bytes(ANDROID_SHADING_AVAILABLE_MODES, {ANDROID_SHADING_MODE_OFF});
    p.bytes(ANDROID_STATISTICS_INFO_AVAILABLE_FACE_DETECT_MODES, {ANDROID_STATISTICS_FACE_DETECT_MODE_OFF});
    p.bytes(ANDROID_STATISTICS_INFO_AVAILABLE_HOT_PIXEL_MAP_MODES, {ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE_OFF});
    p.bytes(ANDROID_STATISTICS_INFO_AVAILABLE_LENS_SHADING_MAP_MODES, {ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_OFF});
    p.set<int32_t>(ANDROID_STATISTICS_INFO_MAX_FACE_COUNT, {0});
    p.set<int32_t>(ANDROID_SYNC_MAX_LATENCY, {ANDROID_SYNC_MAX_LATENCY_UNKNOWN});

    static const int32_t requests[] = {ANDROID_COLOR_CORRECTION_ABERRATION_MODE, ANDROID_CONTROL_AE_ANTIBANDING_MODE, ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION, ANDROID_CONTROL_AE_LOCK,
        ANDROID_CONTROL_AE_MODE, ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER, ANDROID_CONTROL_AE_TARGET_FPS_RANGE, ANDROID_CONTROL_AF_MODE, ANDROID_CONTROL_AF_TRIGGER, ANDROID_CONTROL_AWB_LOCK,
        ANDROID_CONTROL_AWB_MODE, ANDROID_CONTROL_CAPTURE_INTENT, ANDROID_CONTROL_EFFECT_MODE, ANDROID_CONTROL_MODE, ANDROID_CONTROL_SCENE_MODE, ANDROID_CONTROL_VIDEO_STABILIZATION_MODE,
        ANDROID_CONTROL_ZOOM_RATIO, ANDROID_FLASH_MODE, ANDROID_JPEG_ORIENTATION, ANDROID_JPEG_QUALITY, ANDROID_JPEG_THUMBNAIL_QUALITY, ANDROID_JPEG_THUMBNAIL_SIZE, ANDROID_LENS_FOCAL_LENGTH,
        ANDROID_LENS_OPTICAL_STABILIZATION_MODE, ANDROID_NOISE_REDUCTION_MODE, ANDROID_SCALER_CROP_REGION, ANDROID_SENSOR_TEST_PATTERN_MODE, ANDROID_STATISTICS_FACE_DETECT_MODE,
        ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE};
    std::vector<int32_t> results(requests, requests + sizeof requests / 4);
    for (int32_t k : {ANDROID_CONTROL_AE_STATE, ANDROID_CONTROL_AF_STATE, ANDROID_CONTROL_AWB_STATE, ANDROID_FLASH_STATE, ANDROID_LENS_APERTURE, ANDROID_LENS_STATE, ANDROID_REQUEST_PIPELINE_DEPTH,
             ANDROID_SENSOR_EXPOSURE_TIME, ANDROID_SENSOR_SENSITIVITY, ANDROID_SENSOR_TIMESTAMP, ANDROID_STATISTICS_LENS_SHADING_MAP_MODE, ANDROID_STATISTICS_SCENE_FLICKER})
        results.push_back(k);
    p.put(ANDROID_REQUEST_AVAILABLE_REQUEST_KEYS, requests, sizeof requests / 4);
    p.put(ANDROID_REQUEST_AVAILABLE_RESULT_KEYS, results.data(), results.size());
    std::vector<int32_t> own;
    for (size_t i = 0; i < get_camera_metadata_entry_count(p.m); i++) {
        camera_metadata_entry_t e;
        get_camera_metadata_entry(p.m, i, &e);
        own.push_back(e.tag);
    }
    own.push_back(ANDROID_REQUEST_AVAILABLE_CHARACTERISTICS_KEYS);
    p.put(ANDROID_REQUEST_AVAILABLE_CHARACTERISTICS_KEYS, own.data(), own.size());
    return p.out();
}

static CameraMetadata defaults(RequestTemplate type) {
    Metadata p;
    int intent = type == RequestTemplate::STILL_CAPTURE ? ANDROID_CONTROL_CAPTURE_INTENT_STILL_CAPTURE
               : type == RequestTemplate::VIDEO_RECORD ? ANDROID_CONTROL_CAPTURE_INTENT_VIDEO_RECORD
               : type == RequestTemplate::VIDEO_SNAPSHOT ? ANDROID_CONTROL_CAPTURE_INTENT_VIDEO_SNAPSHOT
                                                         : ANDROID_CONTROL_CAPTURE_INTENT_PREVIEW;
    p.bytes(ANDROID_CONTROL_CAPTURE_INTENT, {intent});
    p.bytes(ANDROID_COLOR_CORRECTION_ABERRATION_MODE, {ANDROID_COLOR_CORRECTION_ABERRATION_MODE_OFF});
    p.bytes(ANDROID_CONTROL_MODE, {ANDROID_CONTROL_MODE_AUTO});
    p.bytes(ANDROID_CONTROL_AE_MODE, {ANDROID_CONTROL_AE_MODE_ON});
    p.bytes(ANDROID_CONTROL_AE_LOCK, {0});
    p.bytes(ANDROID_CONTROL_AE_ANTIBANDING_MODE, {ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO});
    p.bytes(ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER, {ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE});
    p.set<int32_t>(ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION, {0});
    p.set<int32_t>(ANDROID_CONTROL_AE_TARGET_FPS_RANGE, {5, 15});
    p.bytes(ANDROID_CONTROL_AF_MODE, {ANDROID_CONTROL_AF_MODE_OFF});
    p.bytes(ANDROID_CONTROL_AF_TRIGGER, {ANDROID_CONTROL_AF_TRIGGER_IDLE});
    p.bytes(ANDROID_CONTROL_AWB_MODE, {ANDROID_CONTROL_AWB_MODE_AUTO});
    p.bytes(ANDROID_CONTROL_AWB_LOCK, {0});
    p.bytes(ANDROID_CONTROL_EFFECT_MODE, {ANDROID_CONTROL_EFFECT_MODE_OFF});
    p.bytes(ANDROID_CONTROL_SCENE_MODE, {ANDROID_CONTROL_SCENE_MODE_DISABLED});
    p.bytes(ANDROID_CONTROL_VIDEO_STABILIZATION_MODE, {ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF});
    p.set<float>(ANDROID_CONTROL_ZOOM_RATIO, {1});
    p.bytes(ANDROID_FLASH_MODE, {ANDROID_FLASH_MODE_OFF});
    p.set<int32_t>(ANDROID_JPEG_ORIENTATION, {0});
    p.bytes(ANDROID_JPEG_QUALITY, {95});
    p.bytes(ANDROID_JPEG_THUMBNAIL_QUALITY, {90});
    p.set<int32_t>(ANDROID_JPEG_THUMBNAIL_SIZE, {0, 0});
    p.set<float>(ANDROID_LENS_FOCAL_LENGTH, {16});
    p.bytes(ANDROID_LENS_OPTICAL_STABILIZATION_MODE, {ANDROID_LENS_OPTICAL_STABILIZATION_MODE_OFF});
    p.bytes(ANDROID_NOISE_REDUCTION_MODE, {ANDROID_NOISE_REDUCTION_MODE_OFF});
    p.set<int32_t>(ANDROID_SCALER_CROP_REGION, {0, 0, PHOTO_WIDTH, PHOTO_HEIGHT});
    p.set<int32_t>(ANDROID_SENSOR_TEST_PATTERN_MODE, {ANDROID_SENSOR_TEST_PATTERN_MODE_OFF});
    p.bytes(ANDROID_STATISTICS_FACE_DETECT_MODE, {ANDROID_STATISTICS_FACE_DETECT_MODE_OFF});
    p.bytes(ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE, {ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE_OFF});
    return p.out();
}

// The camera program's side

class Hardware {
    live_shared* shared = nullptr;
    size_t size = 0;

  public:
    const live_shared& about() { return *shared; }
    bool open() {
        if (shared) return true;
        int fd = ::open(FOLDER "live", O_RDWR | O_CLOEXEC);
        struct stat s;
        if (fd < 0 || fstat(fd, &s) || s.st_size < LIVE_START) {
            SAY("no camera program: %s", strerror(errno));
            if (fd >= 0) close(fd);
            return false;
        }
        void* p = mmap(nullptr, s.st_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        if (p == MAP_FAILED) return false;
        live_shared* l = static_cast<live_shared*>(p);
        if (l->magic != LIVE_MAGIC || LIVE_START + int64_t(l->width) * l->height * 2 * LIVE_PICTURES > s.st_size) {
            munmap(p, s.st_size);
            return false;
        }
        shared = l;
        size = s.st_size;
        return true;
    }
    // Waits for a picture that is newer than "last". Gives up after a while and returns the one there is.
    const uint8_t* picture(unsigned& last, unsigned& exposure_us, unsigned& iso) {
        shared->wanted++;
        for (int ms = 0; shared->newest == last && ms < 500; ms += 5) usleep(5000);
        last = shared->newest;
        std::atomic_thread_fence(std::memory_order_acquire);
        exposure_us = shared->exposure_us;
        iso = shared->iso;
        return last ? reinterpret_cast<uint8_t*>(shared) + LIVE_START + size_t(shared->width) * shared->height * 2 * (last % LIVE_PICTURES) : nullptr;
    }
    // Takes a photo. Returns the size of the JPEG, or a negative number.
    int photo(uint8_t* to, int room, const std::atomic<bool>& stop) {
        unsigned number = shared->photo_wanted + 1;
        shared->photo_wanted = number;
        for (int64_t end = now() + 60000000000ll; shared->photo_done != number;) {
            if (shared->photo_error == number || stop || now() > end) return -1;
            shared->wanted++;
            usleep(10000);
        }
        int fd = ::open(FOLDER "photo.jpg", O_RDONLY | O_CLOEXEC), got = 0;
        if (fd < 0) return -1;
        for (ssize_t n; got < room && (n = read(fd, to + got, room - got)) > 0;) got += n;
        close(fd);
        return got && got < room ? got : -1;
    }
};
static Hardware hardware;

// Pictures

static uint8_t clamp(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

// The middle of the picture with the shape of the target, in the target's size.
struct Cut {
    int x[640], y[480], width, height;
    bool whole;  // the lines have the size of the target, with pairs of pixels that stay together
    Cut(const live_shared& from, int to_width, int to_height) : width(std::min(to_width, 640)), height(std::min(to_height, 480)) {
        int w = from.width, h = from.height;
        int64_t across = int64_t(to_width) * from.shape_height, down = int64_t(to_height) * from.shape_width;
        if (across < down) w = w * across / down; else h = h * down / across;
        for (int i = 0; i < width; i++) x[i] = (int(from.width) - w) / 2 + i * w / width;
        for (int i = 0; i < height; i++) y[i] = (int(from.height) - h) / 2 + i * h / height;
        whole = w == width && !(x[0] & 1) && !(width & 1);
    }
};

static void to_rgba(const uint8_t* from, int from_width, const Cut& c, uint8_t* to, int stride) {
    for (int j = 0; j < c.height; j++) {
        const uint8_t* row = from + c.y[j] * from_width * 2;
        uint32_t* out = reinterpret_cast<uint32_t*>(to) + j * stride;
        if (j && c.y[j] == c.y[j - 1]) {
            memcpy(out, out - stride, c.width * 4);
            continue;
        }
        if (c.whole) {
            colour_line(out, reinterpret_cast<const uint32_t*>(row) + c.x[0] / 2, c.width);
            continue;
        }
        for (int i = 0; i < c.width; i++) {
            const uint8_t* pair = row + (c.x[i] & ~1) * 2;
            int y = row[c.x[i] * 2 + 1], u = pair[0] - 128, v = pair[2] - 128;
            out[i] = clamp(y + (v * 359 >> 8)) | clamp(y - (u * 88 + v * 183 >> 8)) << 8 | clamp(y + (u * 454 >> 8)) << 16 | 0xff000000u;
        }
    }
}

static void to_yuv(const uint8_t* from, int from_width, const Cut& c, uint8_t* to, int stride, int full_height) {
    uint8_t *u = to + stride * full_height, *v = u + stride / 2 * ((full_height + 1) / 2);
    for (int j = 0; j < c.height; j++) {
        const uint8_t* row = from + c.y[j] * from_width * 2;
        for (int i = 0; i < c.width; i++) to[j * stride + i] = row[c.x[i] * 2 + 1];
        if (j & 1) continue;
        for (int i = 0; i < c.width; i += 2) {
            const uint8_t* pair = row + (c.x[i] & ~1) * 2;
            u[j / 2 * (stride / 2) + i / 2] = pair[0];
            v[j / 2 * (stride / 2) + i / 2] = pair[2];
        }
    }
}

// A buffer from Android, mapped. Only buffers of our own gralloc.c come here.
struct Mapped {
    uint8_t* at = nullptr;
    int size = 0, width = 0, height = 0, stride = 0, format = 0;
    buffer sync{};  // only for picture_sync()
    explicit Mapped(const NativeHandle& h) {
        const int* n = h.ints.data();
        if (h.fds.size() != 1 || int(h.ints.size()) != INTS || n[0] != PICTURE_MAGIC) return;
        size = n[1], width = n[2], height = n[3], stride = n[4], format = n[5];
        void* p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, h.fds[0].get(), 0);
        if (p != MAP_FAILED) at = static_cast<uint8_t*>(p);
        sync.chip = n[6];
        sync.fd = sync.chip ? fcntl(h.fds[0].get(), F_DUPFD_CLOEXEC, 0) : -1;
    }
    void written() const { picture_sync(&sync, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE); }
    ~Mapped() {
        if (at) munmap(at, size);
        if (sync.fd >= 0) close(sync.fd);
    }
};

class Session : public BnCameraDeviceSession {
    struct Work {
        int number;
        std::vector<uint8_t> settings;
        struct Out { int stream; int64_t id; std::shared_ptr<Mapped> to; ndk::ScopedFileDescriptor fence; };
        std::vector<Out> outs;
    };
    std::shared_ptr<ICameraDeviceCallback> android;
    std::mutex lock;
    std::condition_variable news;
    std::deque<Work> queue, photos;
    bool busy = false, saving = false;
    std::atomic<bool> ended{false}, flushing{false};
    std::map<std::pair<int, int64_t>, std::shared_ptr<Mapped>> buffers;
    std::vector<uint8_t> settings;
    std::thread worker, saver;
    unsigned last = 0;

    void error(int frame, int stream, ErrorCode code) {
        NotifyMsg m;
        m.set<NotifyMsg::error>(ErrorMsg{frame, stream, code});
        android->notify({m});
    }
    static StreamBuffer answer(const Work::Out& o, bool good) {
        StreamBuffer b;
        b.streamId = o.stream;
        b.bufferId = o.id;
        b.status = good ? BufferStatus::OK : BufferStatus::ERROR;
        return b;
    }
    static CaptureResult result(int frame) {
        CaptureResult r;
        r.frameNumber = frame;
        r.fmqResultSize = 0;
        r.inputBuffer.streamId = -1;
        r.inputBuffer.bufferId = 0;
        r.partialResult = 0;
        return r;
    }
    void give_back(Work& w) {
        error(w.number, -1, ErrorCode::ERROR_REQUEST);
        CaptureResult r = result(w.number);
        for (auto& o : w.outs) r.outputBuffers.push_back(answer(o, false));
        send(r);
    }
    void send(CaptureResult& r) {
        std::vector<CaptureResult> all;
        all.push_back(std::move(r));
        android->processCaptureResult(all);
    }
    void serve(Work& w) {
        unsigned exposure = 0, iso = 0;
        const uint8_t* picture = hardware.picture(last, exposure, iso);
        int64_t time = now();
        NotifyMsg shutter;
        shutter.set<NotifyMsg::shutter>(ShutterMsg{w.number, time, time});
        android->notify({shutter});

        Metadata m;
        camera_metadata_t* old = reinterpret_cast<camera_metadata_t*>(w.settings.data());
        if (!w.settings.empty()) append_camera_metadata(m.m, old);
        m.bytes(ANDROID_CONTROL_AE_STATE, {ANDROID_CONTROL_AE_STATE_CONVERGED});
        m.bytes(ANDROID_CONTROL_AF_STATE, {ANDROID_CONTROL_AF_STATE_INACTIVE});
        m.bytes(ANDROID_CONTROL_AWB_STATE, {ANDROID_CONTROL_AWB_STATE_CONVERGED});
        m.bytes(ANDROID_FLASH_STATE, {ANDROID_FLASH_STATE_UNAVAILABLE});
        m.set<float>(ANDROID_LENS_APERTURE, {3.5});
        m.bytes(ANDROID_LENS_STATE, {ANDROID_LENS_STATE_STATIONARY});
        m.bytes(ANDROID_REQUEST_PIPELINE_DEPTH, {4});
        m.set<int64_t>(ANDROID_SENSOR_TIMESTAMP, {time});
        m.set<int64_t>(ANDROID_SENSOR_EXPOSURE_TIME, {exposure * 1000ll});
        m.set<int32_t>(ANDROID_SENSOR_SENSITIVITY, {int32_t(iso)});
        m.bytes(ANDROID_STATISTICS_LENS_SHADING_MAP_MODE, {ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_OFF});
        m.bytes(ANDROID_STATISTICS_SCENE_FLICKER, {ANDROID_STATISTICS_SCENE_FLICKER_NONE});

        CaptureResult r = result(w.number);
        r.partialResult = 1;
        r.result = m.out();
        for (auto& o : w.outs) {
            bool good = o.to && o.to->at;
            if (o.fence.get() >= 0) {
                pollfd p = {o.fence.get(), POLLIN, 0};
                poll(&p, 1, 3000);
            }
            if (good && o.to->format == HAL_PIXEL_FORMAT_BLOB) {
                std::lock_guard<std::mutex> l(lock);
                Work photo{w.number, {}, {}};
                photo.outs.push_back(std::move(o));
                photos.push_back(std::move(photo));
                news.notify_all();
                continue;  // its buffer follows later, the preview goes on
            }
            good = good && picture;
            if (good) {
                Cut c(hardware.about(), o.to->width, o.to->height);
                if (o.to->format == HAL_PIXEL_FORMAT_YCbCr_420_888) to_yuv(picture, hardware.about().width, c, o.to->at, o.to->stride, o.to->height);
                else to_rgba(picture, hardware.about().width, c, o.to->at, o.to->stride);
                o.to->written();
            } else {
                error(w.number, o.stream, ErrorCode::ERROR_BUFFER);
            }
            r.outputBuffers.push_back(answer(o, good));
        }
        send(r);
    }
    void save(Work& w) {
        const Work::Out& o = w.outs[0];
        int64_t start = now();
        CameraBlob end{CameraBlobId::JPEG, flushing ? -1 : hardware.photo(o.to->at, o.to->size - int(sizeof(CameraBlob)), flushing)};
        bool good = end.blobSizeBytes > 0;
        if (good) memcpy(o.to->at + o.to->width - sizeof end, &end, sizeof end);  // Android looks for it at the end of the width it asked for
        else error(w.number, o.stream, ErrorCode::ERROR_BUFFER);
        SAY("photo: %d bytes after %lld ms", end.blobSizeBytes, (long long)(now() - start) / 1000000);
        CaptureResult r = result(w.number);
        r.outputBuffers.push_back(answer(o, good));
        send(r);
    }
    void run_photos() {
        std::unique_lock<std::mutex> l(lock);
        for (;;) {
            saving = false;
            news.notify_all();
            news.wait(l, [&] { return !photos.empty() || (ended && queue.empty() && !busy); });
            if (photos.empty()) return;
            Work w = std::move(photos.front());
            photos.pop_front();
            saving = true;
            l.unlock();
            save(w);
            l.lock();
        }
    }
    void run() {
        std::unique_lock<std::mutex> l(lock);
        for (;;) {
            busy = false;
            news.notify_all();
            news.wait(l, [&] { return ended || !queue.empty(); });
            if (queue.empty()) return;
            Work w = std::move(queue.front());
            queue.pop_front();
            busy = true;
            bool drop = ended || flushing;
            l.unlock();
            if (drop) give_back(w); else serve(w);
            l.lock();
        }
    }

  public:
    explicit Session(std::shared_ptr<ICameraDeviceCallback> callback) : android(std::move(callback)), worker([this] { run(); }), saver([this] { run_photos(); }) {}
    ~Session() { end(); }
    void end() {
        {
            std::lock_guard<std::mutex> l(lock);
            ended = flushing = true;
            news.notify_all();
        }
        if (worker.joinable()) worker.join();
        if (saver.joinable()) saver.join();
    }
    bool open() { return !ended; }

    ScopedAStatus close() override {
        end();
        buffers.clear();
        SAY("closed");
        return ok();
    }
    ScopedAStatus configureStreams(const StreamConfiguration& wanted, std::vector<HalStream>* out) override {
        flush();
        std::set<int> streams;
        int photos = 0, others = 0;
        for (auto& s : wanted.streams) {
            bool blob = s.format == PixelFormat::BLOB, known = blob && s.width == PHOTO_WIDTH && s.height == PHOTO_HEIGHT;
            for (auto& size : SIZES) known |= !blob && s.width == size.width && s.height == size.height;
            SAY("stream %d: %dx%d, format %x, use %llx%s", s.id, s.width, s.height, int(s.format), (long long)s.usage, known ? "" : " REFUSED");
            if (!known || s.streamType != StreamType::OUTPUT) return refuse(Status::ILLEGAL_ARGUMENT);
            (blob ? photos : others)++;
            HalStream h;
            h.id = s.id;
            h.overrideFormat = s.format == PixelFormat::IMPLEMENTATION_DEFINED ? PixelFormat::RGBA_8888 : s.format;
            h.producerUsage = BufferUsage::CPU_WRITE_OFTEN;
            h.consumerUsage = BufferUsage(0);
            h.maxBuffers = blob ? 1 : 3;
            h.overrideDataSpace = s.dataSpace;
            h.supportOffline = false;
            out->push_back(h);
            streams.insert(s.id);
        }
        if (photos > 1 || others > 2) return refuse(Status::ILLEGAL_ARGUMENT);
        std::lock_guard<std::mutex> l(lock);
        for (auto i = buffers.begin(); i != buffers.end();) i = streams.count(i->first.first) ? std::next(i) : buffers.erase(i);
        return ok();
    }
    ScopedAStatus constructDefaultRequestSettings(RequestTemplate type, CameraMetadata* out) override {
        if (type == RequestTemplate::MANUAL || type == RequestTemplate::ZERO_SHUTTER_LAG) return refuse(Status::ILLEGAL_ARGUMENT);
        *out = defaults(type);
        return ok();
    }
    ScopedAStatus flush() override {
        std::unique_lock<std::mutex> l(lock);
        flushing = true;
        news.wait(l, [&] { return queue.empty() && !busy && photos.empty() && !saving; });
        flushing = ended.load();
        return ok();
    }
    ScopedAStatus getCaptureRequestMetadataQueue(Queue<int8_t>* out) override { return ok(); }  // empty: settings come in the request itself
    ScopedAStatus getCaptureResultMetadataQueue(Queue<int8_t>* out) override { return ok(); }
    ScopedAStatus isReconfigurationRequired(const CameraMetadata&, const CameraMetadata&, bool* out) override {
        *out = false;
        return ok();
    }
    ScopedAStatus processCaptureRequest(const std::vector<CaptureRequest>& requests, const std::vector<BufferCache>& gone, int32_t* done) override {
        *done = 0;
        std::lock_guard<std::mutex> l(lock);
        if (ended) return refuse(Status::INTERNAL_ERROR);
        for (auto& g : gone) buffers.erase({g.streamId, g.bufferId});
        for (auto& r : requests) {
            if (!r.settings.metadata.empty()) settings = r.settings.metadata;
            if (settings.empty() || r.outputBuffers.empty() || r.inputBuffer.streamId >= 0) return refuse(Status::ILLEGAL_ARGUMENT);
            Work w{r.frameNumber, settings, {}};
            for (auto& b : r.outputBuffers) {
                auto& known = buffers[{b.streamId, b.bufferId}];
                if (!b.buffer.fds.empty()) known = std::make_shared<Mapped>(b.buffer);
                if (!known || !known->at) SAY("frame %d: buffer %lld of stream %d is not from our gralloc", r.frameNumber, (long long)b.bufferId, b.streamId);
                w.outs.push_back({b.streamId, b.bufferId, known, ndk::ScopedFileDescriptor(b.acquireFence.fds.empty() ? -1 : dup(b.acquireFence.fds[0].get()))});
            }
            queue.push_back(std::move(w));
            ++*done;
        }
        news.notify_all();
        return ok();
    }
    ScopedAStatus signalStreamFlush(const std::vector<int32_t>&, int32_t) override { return ok(); }
    ScopedAStatus switchToOffline(const std::vector<int32_t>&, CameraOfflineSessionInfo*, std::shared_ptr<ICameraOfflineSession>*) override { return refuse(Status::OPERATION_NOT_SUPPORTED); }
    ScopedAStatus repeatingRequestEnd(int32_t, const std::vector<int32_t>&) override { return ok(); }
};

class Device : public BnCameraDevice {
    std::weak_ptr<Session> session;

  public:
    ScopedAStatus getCameraCharacteristics(CameraMetadata* out) override {
        *out = properties();
        return ok();
    }
    ScopedAStatus getPhysicalCameraCharacteristics(const std::string&, CameraMetadata*) override { return refuse(Status::ILLEGAL_ARGUMENT); }
    ScopedAStatus getResourceCost(CameraResourceCost* out) override {
        out->resourceCost = 100;
        return ok();
    }
    ScopedAStatus isStreamCombinationSupported(const StreamConfiguration& c, bool* out) override {
        int photos = 0;
        for (auto& s : c.streams) photos += s.format == PixelFormat::BLOB;
        *out = photos < 2 && c.streams.size() - photos < 3;
        return ok();
    }
    ScopedAStatus open(const std::shared_ptr<ICameraDeviceCallback>& callback, std::shared_ptr<ICameraDeviceSession>* out) override {
        auto old = session.lock();
        if (old && old->open()) return refuse(Status::CAMERA_IN_USE);
        if (!hardware.open()) return refuse(Status::INTERNAL_ERROR);
        auto s = ndk::SharedRefBase::make<Session>(callback);
        session = s;
        *out = s;
        SAY("opened");
        return ok();
    }
    ScopedAStatus openInjectionSession(const std::shared_ptr<ICameraDeviceCallback>&, std::shared_ptr<ICameraInjectionSession>*) override { return refuse(Status::OPERATION_NOT_SUPPORTED); }
    ScopedAStatus setTorchMode(bool) override { return refuse(Status::OPERATION_NOT_SUPPORTED); }
    ScopedAStatus turnOnTorchWithStrengthLevel(int32_t) override { return refuse(Status::OPERATION_NOT_SUPPORTED); }
    ScopedAStatus getTorchStrengthLevel(int32_t*) override { return refuse(Status::OPERATION_NOT_SUPPORTED); }
};

class Provider : public BnCameraProvider {
    std::shared_ptr<Device> device = ndk::SharedRefBase::make<Device>();
    static constexpr const char* NAME = "device@1.1/internal/0";

  public:
    ScopedAStatus setCallback(const std::shared_ptr<ICameraProviderCallback>&) override { return ok(); }  // nothing ever changes
    ScopedAStatus getVendorTags(std::vector<VendorTagSection>*) override { return ok(); }
    ScopedAStatus getCameraIdList(std::vector<std::string>* out) override {
        out->push_back(NAME);
        return ok();
    }
    ScopedAStatus getCameraDeviceInterface(const std::string& name, std::shared_ptr<ICameraDevice>* out) override {
        if (name != NAME) return refuse(Status::ILLEGAL_ARGUMENT);
        *out = device;
        return ok();
    }
    ScopedAStatus notifyDeviceStateChange(int64_t) override { return ok(); }
    ScopedAStatus getConcurrentCameraIds(std::vector<ConcurrentCameraIdCombination>*) override { return ok(); }
    ScopedAStatus isConcurrentStreamCombinationSupported(const std::vector<CameraIdAndStreamCombination>&, bool* out) override {
        *out = false;
        return ok();
    }
};

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();
    auto provider = ndk::SharedRefBase::make<Provider>();
    int e = AServiceManager_addService(provider->asBinder().get(), "android.hardware.camera.provider.ICameraProvider/internal/0");
    SAY("service started: %d", e);
    if (e) return 1;
    ABinderProcess_joinThreadPool();
}
