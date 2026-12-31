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
#include <linux/futex.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <system/camera_metadata.h>
#include <system/camera_vendor_tags.h>
extern "C" int set_camera_metadata_vendor_ops(const vendor_tag_ops_t*);  // in camera_metadata.c, but only in a private header
#include <system/graphics.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include "../../initramfs/style.h"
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
static const int STEP = 3, MOST_STEPS = 9;  // exposure compensation: thirds of a stop, up to three stops
static const struct { int width, height; } SIZES[] = {{640, 360}, {624, 416}, {540, 360}, {480, 320}, {240, 160}};  // all of live view, for our own app, and the photo's shape: without that CameraX cuts every photo and encodes it again

static const int ISO_MOST = 25600, ISO_SENSOR = 1600;  // above that the camera program makes the developed picture lighter
static const float APERTURES[] = {1.4, 1.6, 1.8, 2, 2.2, 2.5, 2.8, 3.2, 3.5, 4, 4.5, 5, 5.6, 6.3, 7.1, 8, 9, 10, 11, 13, 14, 16, 18, 20, 22};
static const struct { uint8_t mode; int kelvin; } LAMPS[] = {{ANDROID_CONTROL_AWB_MODE_INCANDESCENT, 2850}, {ANDROID_CONTROL_AWB_MODE_WARM_FLUORESCENT, 3000}, {ANDROID_CONTROL_AWB_MODE_FLUORESCENT, 4200},
    {ANDROID_CONTROL_AWB_MODE_DAYLIGHT, 5200}, {ANDROID_CONTROL_AWB_MODE_CLOUDY_DAYLIGHT, 6000}, {ANDROID_CONTROL_AWB_MODE_SHADE, 7500}, {ANDROID_CONTROL_AWB_MODE_TWILIGHT, 9900}};

// Settings and properties, in Android's own form

// What a photographer sets on this camera and Android has no words for. With automatic exposure on, a time, ISO or aperture that is not 0 stays, and the camera decides about the others.
enum Own : uint32_t { OWN_TIME = uint32_t(VENDOR_SECTION_START), OWN_ISO, OWN_APERTURE, OWN_KELVIN,
    OWN_LOOK,  // Creative Style, contrast, saturation, sharpness, Picture Effect
    OWN_METERING, OWN_ZOOM, OWN_LINES, OWN_HALF, OWN_PEAKING, OWN_CLOSER,
    OWN_RAW,
    OWN_WHITE, OWN_WHITE_MEASURED,
    OWN_ISO_LEAST, OWN_ISO_MOST,
    OWN_NOISE,
    OWN_RANGE,
    OWN_WARMER, OWN_TIME_FIRST, OWN_TIME_MOST, OWN_TAKEN, OWN_MOVING, OWN_BACKLIT,
    OWN_PHOTO_TIME, OWN_PHOTO_ISO, OWN_PHOTO_APERTURE, OWN_OFF, OWN_BARS, OWN_FOCAL, OWN_FLASH_READY, OWN_ABLE,
    OWN_ZEBRA,
    OWN_FLASH_SLOW, OWN_FLASH_MORE,
    OWN_FOCUS_ON, OWN_FOCUS_EARLY, OWN_FOCUS_BY, OWN_FOCUS_WINDOWS, OWN_FACES, OWN_LOCK_ON, OWN_LOCKED,
    OWN_BUTTON, OWN_PRESS, OWN_PRESSED, OWN_SHOWN,
    OWN_END };
static const struct { const char* name; int type; char use; } OWN[] = {  // use: q in requests, r in results, c a property of the camera
    {"time", TYPE_INT64, 'q'}, {"iso", TYPE_INT32, 'q'}, {"aperture", TYPE_FLOAT, 'q'}, {"kelvin", TYPE_INT32, 'q'},
    {"look", TYPE_INT32, 'q'},
    {"metering", TYPE_INT32, 'q'}, {"zoom", TYPE_INT32, 'q'}, {"lines", TYPE_INT32, 'q'}, {"half", TYPE_INT32, 'q'}, {"peaking", TYPE_INT32, 'q'}, {"closer", TYPE_INT32, 'q'},
    {"raw", TYPE_INT32, 'q'},  // RAW_ in shared.h
    {"white", TYPE_INT32, 'q'}, {"whiteMeasured", TYPE_INT32, 'r'},  // gains for red and blue, steps to amber and to green, a new number to measure. The answer: that number, red, blue
    {"isoLeast", TYPE_INT32, 'q'}, {"isoMost", TYPE_INT32, 'q'},
    {"noise", TYPE_INT32, 'q'},
    {"range", TYPE_INT32, 'q'},
    {"warmer", TYPE_INT32, 'q'}, {"timeFirst", TYPE_INT32, 'q'}, {"timeMost", TYPE_INT32, 'q'}, {"taken", TYPE_INT32, 'r'},  // as in shared.h, times in us. taken: photos of this app that need the sensor no more
    {"moving", TYPE_INT32, 'r'}, {"backlit", TYPE_INT32, 'r'},
    {"photoTime", TYPE_INT64, 'r'}, {"photoIso", TYPE_INT32, 'r'}, {"photoAperture", TYPE_FLOAT, 'r'}, {"off", TYPE_INT32, 'r'}, {"bars", TYPE_INT32, 'r'}, {"focal", TYPE_FLOAT, 'r'}, {"flashReady", TYPE_INT32, 'r'},
    {"able", TYPE_INT32, 'c'},
    {"zebra", TYPE_INT32, 'q'},
    {"flashSlow", TYPE_INT32, 'q'}, {"flashMore", TYPE_INT32, 'q'},  // 1: with the flash always on, Slow Sync. Thirds of a stop for the flash alone
    {"focusOn", TYPE_INT32, 'q'}, {"focusEarly", TYPE_INT32, 'q'}, {"focusBy", TYPE_INT32, 'q'}, {"focusWindows", TYPE_INT32, 'r'}, {"faces", TYPE_INT32, 'r'}, {"lockOn", TYPE_INT32, 'q'}, {"locked", TYPE_INT32, 'r'},
    {"button", TYPE_INT32, 'q'}, {"press", TYPE_INT32, 'q'}, {"pressed", TYPE_INT32, 'r'}, {"shown", TYPE_INT32, 'r'},  // button: live_ready.armed, hold and seen. press: what the photo is for, or the start or stop of the focus. pressed: live_shared.press. shown: as there
};
static_assert(sizeof OWN / sizeof *OWN == OWN_END - OWN_TIME);
static const char OWN_SECTION[] = "local.a5100";

static const vendor_tag_ops_t own_tags = {
    [](const vendor_tag_ops_t*) { return int(OWN_END - OWN_TIME); },
    [](const vendor_tag_ops_t*, uint32_t* all) { for (uint32_t t = OWN_TIME; t < OWN_END; t++) *all++ = t; },
    [](const vendor_tag_ops_t*, uint32_t) { return OWN_SECTION; },
    [](const vendor_tag_ops_t*, uint32_t t) { return t < OWN_END ? OWN[t - OWN_TIME].name : nullptr; },
    [](const vendor_tag_ops_t*, uint32_t t) { return t < OWN_END ? OWN[t - OWN_TIME].type : -1; }, {}};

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

static float dioptres(unsigned int thousandths) { return thousandths / 1000.f; }

static CameraMetadata properties(const live_shared& about) {
    Metadata p;
    bool lens = about.able & ABLE_APERTURE, focus = about.able & ABLE_FOCUS, flash = about.able & ABLE_FLASH;
    p.bytes(ANDROID_INFO_SUPPORTED_HARDWARE_LEVEL, {ANDROID_INFO_SUPPORTED_HARDWARE_LEVEL_LIMITED});
    p.bytes(ANDROID_REQUEST_AVAILABLE_CAPABILITIES, {ANDROID_REQUEST_AVAILABLE_CAPABILITIES_BACKWARD_COMPATIBLE, ANDROID_REQUEST_AVAILABLE_CAPABILITIES_MANUAL_SENSOR});
    p.set<int32_t>(ANDROID_REQUEST_MAX_NUM_OUTPUT_STREAMS, {0, 2, 1});
    p.set<int32_t>(ANDROID_REQUEST_MAX_NUM_INPUT_STREAMS, {0});
    p.set<int32_t>(ANDROID_REQUEST_PARTIAL_RESULT_COUNT, {1});
    p.bytes(ANDROID_REQUEST_PIPELINE_MAX_DEPTH, {4});

    p.bytes(ANDROID_COLOR_CORRECTION_AVAILABLE_ABERRATION_MODES, {ANDROID_COLOR_CORRECTION_ABERRATION_MODE_OFF});
    p.bytes(ANDROID_CONTROL_AE_AVAILABLE_ANTIBANDING_MODES, {ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO});
    if (flash) p.bytes(ANDROID_CONTROL_AE_AVAILABLE_MODES, {ANDROID_CONTROL_AE_MODE_OFF, ANDROID_CONTROL_AE_MODE_ON, ANDROID_CONTROL_AE_MODE_ON_AUTO_FLASH, ANDROID_CONTROL_AE_MODE_ON_ALWAYS_FLASH});
    else p.bytes(ANDROID_CONTROL_AE_AVAILABLE_MODES, {ANDROID_CONTROL_AE_MODE_OFF, ANDROID_CONTROL_AE_MODE_ON});
    p.set<int32_t>(ANDROID_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES, {5, 15, 15, 15});
    p.set<int32_t>(ANDROID_CONTROL_AE_COMPENSATION_RANGE, {-MOST_STEPS, MOST_STEPS});
    p.set<camera_metadata_rational_t>(ANDROID_CONTROL_AE_COMPENSATION_STEP, {{1, STEP}});
    p.bytes(ANDROID_CONTROL_AE_LOCK_AVAILABLE, {1});
    if (focus) p.bytes(ANDROID_CONTROL_AF_AVAILABLE_MODES, {ANDROID_CONTROL_AF_MODE_OFF, ANDROID_CONTROL_AF_MODE_AUTO, ANDROID_CONTROL_AF_MODE_CONTINUOUS_PICTURE});
    else p.bytes(ANDROID_CONTROL_AF_AVAILABLE_MODES, {ANDROID_CONTROL_AF_MODE_OFF});
    p.bytes(ANDROID_CONTROL_AVAILABLE_EFFECTS, {ANDROID_CONTROL_EFFECT_MODE_OFF});
    p.bytes(ANDROID_CONTROL_AVAILABLE_MODES, {ANDROID_CONTROL_MODE_OFF, ANDROID_CONTROL_MODE_AUTO});
    p.bytes(ANDROID_CONTROL_AVAILABLE_SCENE_MODES, {ANDROID_CONTROL_SCENE_MODE_DISABLED});
    p.bytes(ANDROID_CONTROL_AVAILABLE_VIDEO_STABILIZATION_MODES, {ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF});
    std::vector<uint8_t> lamps = {ANDROID_CONTROL_AWB_MODE_OFF, ANDROID_CONTROL_AWB_MODE_AUTO};
    for (auto& l : LAMPS) lamps.push_back(l.mode);
    p.put(ANDROID_CONTROL_AWB_AVAILABLE_MODES, lamps.data(), lamps.size());
    p.bytes(ANDROID_CONTROL_AWB_LOCK_AVAILABLE, {1});
    p.set<int32_t>(ANDROID_CONTROL_MAX_REGIONS, {1, 0, focus});
    p.set<float>(ANDROID_CONTROL_ZOOM_RATIO_RANGE, {1, 1});
    p.bytes(ANDROID_EDGE_AVAILABLE_EDGE_MODES, {ANDROID_EDGE_MODE_OFF});
    p.bytes(ANDROID_FLASH_INFO_AVAILABLE, {flash});
    p.bytes(ANDROID_HOT_PIXEL_AVAILABLE_HOT_PIXEL_MODES, {ANDROID_HOT_PIXEL_MODE_OFF});
    p.bytes(ANDROID_NOISE_REDUCTION_AVAILABLE_NOISE_REDUCTION_MODES, {ANDROID_NOISE_REDUCTION_MODE_OFF});
    p.set<int32_t>(ANDROID_JPEG_AVAILABLE_THUMBNAIL_SIZES, {0, 0});
    p.set<int32_t>(ANDROID_JPEG_MAX_SIZE, {PHOTO_BYTES});

    p.bytes(ANDROID_LENS_FACING, {ANDROID_LENS_FACING_BACK});
    std::vector<float> apertures, focals = {about.focal_least / 10.f};
    for (float a : APERTURES) if (lens && a * 100 >= about.widest && a * 100 <= about.narrowest) apertures.push_back(a);
    if (!lens) apertures.push_back(about.widest / 100.f);
    if (about.focal_most > about.focal_least) focals.push_back(about.focal_most / 10.f);
    p.put(ANDROID_LENS_INFO_AVAILABLE_APERTURES, apertures.data(), apertures.size());
    p.set<float>(ANDROID_LENS_INFO_AVAILABLE_FILTER_DENSITIES, {0});
    p.put(ANDROID_LENS_INFO_AVAILABLE_FOCAL_LENGTHS, focals.data(), focals.size());
    p.bytes(ANDROID_LENS_INFO_AVAILABLE_OPTICAL_STABILIZATION, {ANDROID_LENS_OPTICAL_STABILIZATION_MODE_OFF});
    p.set<float>(ANDROID_LENS_INFO_HYPERFOCAL_DISTANCE, {0});
    p.set<float>(ANDROID_LENS_INFO_MINIMUM_FOCUS_DISTANCE, {focus ? dioptres(about.closest) : 0});
    p.bytes(ANDROID_LENS_INFO_FOCUS_DISTANCE_CALIBRATION, {ANDROID_LENS_INFO_FOCUS_DISTANCE_CALIBRATION_APPROXIMATE});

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
    p.set<int64_t>(ANDROID_SENSOR_INFO_MAX_FRAME_DURATION, {std::max<int64_t>(1000000000, about.time_most * 1000ll)});
    p.set<int64_t>(ANDROID_SENSOR_INFO_EXPOSURE_TIME_RANGE, {about.time_least * 1000ll, about.time_most * 1000ll});
    p.set<int32_t>(ANDROID_SENSOR_INFO_SENSITIVITY_RANGE, {100, ISO_MOST});
    p.set<int32_t>(ANDROID_SENSOR_MAX_ANALOG_SENSITIVITY, {ISO_SENSOR});
    p.set<int32_t>(OWN_ABLE, {int32_t(about.able)});
    p.bytes(ANDROID_SENSOR_INFO_TIMESTAMP_SOURCE, {ANDROID_SENSOR_INFO_TIMESTAMP_SOURCE_UNKNOWN});
    p.set<int32_t>(ANDROID_SENSOR_AVAILABLE_TEST_PATTERN_MODES, {ANDROID_SENSOR_TEST_PATTERN_MODE_OFF});
    p.set<int32_t>(ANDROID_SENSOR_ORIENTATION, {0});
    p.bytes(ANDROID_SHADING_AVAILABLE_MODES, {ANDROID_SHADING_MODE_OFF});
    p.bytes(ANDROID_STATISTICS_INFO_AVAILABLE_FACE_DETECT_MODES, {ANDROID_STATISTICS_FACE_DETECT_MODE_OFF, ANDROID_STATISTICS_FACE_DETECT_MODE_SIMPLE});
    p.bytes(ANDROID_STATISTICS_INFO_AVAILABLE_HOT_PIXEL_MAP_MODES, {ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE_OFF});
    p.bytes(ANDROID_STATISTICS_INFO_AVAILABLE_LENS_SHADING_MAP_MODES, {ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_OFF});
    p.set<int32_t>(ANDROID_STATISTICS_INFO_MAX_FACE_COUNT, {LIVE_FACES});
    p.set<int32_t>(ANDROID_SYNC_MAX_LATENCY, {ANDROID_SYNC_MAX_LATENCY_UNKNOWN});

    std::vector<int32_t> requests = {ANDROID_COLOR_CORRECTION_ABERRATION_MODE, ANDROID_CONTROL_AE_ANTIBANDING_MODE, ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION, ANDROID_CONTROL_AE_LOCK,
        ANDROID_CONTROL_AE_MODE, ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER, ANDROID_CONTROL_AE_TARGET_FPS_RANGE, ANDROID_CONTROL_AF_MODE, ANDROID_CONTROL_AF_TRIGGER, ANDROID_CONTROL_AWB_LOCK,
        ANDROID_CONTROL_AWB_MODE, ANDROID_CONTROL_CAPTURE_INTENT, ANDROID_CONTROL_EFFECT_MODE, ANDROID_CONTROL_MODE, ANDROID_CONTROL_SCENE_MODE, ANDROID_CONTROL_VIDEO_STABILIZATION_MODE,
        ANDROID_CONTROL_ZOOM_RATIO, ANDROID_FLASH_MODE, ANDROID_JPEG_ORIENTATION, ANDROID_JPEG_QUALITY, ANDROID_JPEG_THUMBNAIL_QUALITY, ANDROID_JPEG_THUMBNAIL_SIZE, ANDROID_LENS_FOCAL_LENGTH,
        ANDROID_LENS_OPTICAL_STABILIZATION_MODE, ANDROID_NOISE_REDUCTION_MODE, ANDROID_SCALER_CROP_REGION, ANDROID_SENSOR_TEST_PATTERN_MODE, ANDROID_STATISTICS_FACE_DETECT_MODE,
        ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE, ANDROID_SENSOR_EXPOSURE_TIME, ANDROID_SENSOR_SENSITIVITY, ANDROID_SENSOR_FRAME_DURATION, ANDROID_CONTROL_AE_REGIONS};
    if (lens) requests.push_back(ANDROID_LENS_APERTURE);
    if (focus) requests.insert(requests.end(), {ANDROID_LENS_FOCUS_DISTANCE, ANDROID_CONTROL_AF_REGIONS});
    for (uint32_t t = OWN_TIME; t < OWN_END; t++) if (OWN[t - OWN_TIME].use == 'q') requests.push_back(t);
    std::vector<int32_t> results = requests;
    for (uint32_t t = OWN_TIME; t < OWN_END; t++) if (OWN[t - OWN_TIME].use == 'r') results.push_back(t);
    if (!lens) results.push_back(ANDROID_LENS_APERTURE);
    for (int32_t k : {ANDROID_CONTROL_AE_STATE, ANDROID_CONTROL_AF_STATE, ANDROID_CONTROL_AWB_STATE, ANDROID_FLASH_STATE, ANDROID_LENS_STATE, ANDROID_REQUEST_PIPELINE_DEPTH, ANDROID_SENSOR_TIMESTAMP, ANDROID_STATISTICS_LENS_SHADING_MAP_MODE, ANDROID_STATISTICS_SCENE_FLICKER,
                      ANDROID_STATISTICS_FACE_RECTANGLES, ANDROID_STATISTICS_FACE_SCORES})
        results.push_back(k);
    p.put(ANDROID_REQUEST_AVAILABLE_REQUEST_KEYS, requests.data(), requests.size());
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

static CameraMetadata defaults(RequestTemplate type, const live_shared& about) {
    Metadata p;
    int intent = type == RequestTemplate::STILL_CAPTURE ? ANDROID_CONTROL_CAPTURE_INTENT_STILL_CAPTURE
               : type == RequestTemplate::VIDEO_RECORD ? ANDROID_CONTROL_CAPTURE_INTENT_VIDEO_RECORD
               : type == RequestTemplate::MANUAL ? ANDROID_CONTROL_CAPTURE_INTENT_MANUAL
               : type == RequestTemplate::VIDEO_SNAPSHOT ? ANDROID_CONTROL_CAPTURE_INTENT_VIDEO_SNAPSHOT
                                                         : ANDROID_CONTROL_CAPTURE_INTENT_PREVIEW;
    p.bytes(ANDROID_CONTROL_CAPTURE_INTENT, {intent});
    p.bytes(ANDROID_COLOR_CORRECTION_ABERRATION_MODE, {ANDROID_COLOR_CORRECTION_ABERRATION_MODE_OFF});
    p.bytes(ANDROID_CONTROL_MODE, {ANDROID_CONTROL_MODE_AUTO});
    p.bytes(ANDROID_CONTROL_AE_MODE, {type == RequestTemplate::MANUAL ? ANDROID_CONTROL_AE_MODE_OFF : ANDROID_CONTROL_AE_MODE_ON});
    p.set<int64_t>(ANDROID_SENSOR_EXPOSURE_TIME, {20000000});
    p.set<int32_t>(ANDROID_SENSOR_SENSITIVITY, {400});
    p.set<int64_t>(ANDROID_SENSOR_FRAME_DURATION, {FRAME_NS});
    p.set<float>(ANDROID_LENS_APERTURE, {about.widest / 100.f});
    if (about.able & ABLE_FOCUS) p.set<float>(ANDROID_LENS_FOCUS_DISTANCE, {0});
    p.set<int64_t>(OWN_TIME, {0});
    for (uint32_t t : {OWN_ISO, OWN_KELVIN, OWN_METERING, OWN_ZOOM, OWN_LINES, OWN_HALF, OWN_PEAKING, OWN_CLOSER}) p.set<int32_t>(t, {0});
    p.set<int32_t>(OWN_LOOK, {0, 0, 0, 0, 0});
    for (uint32_t t : {OWN_ISO_LEAST, OWN_ISO_MOST}) p.set<int32_t>(t, {0});
    p.set<int32_t>(OWN_NOISE, {NOISE_NORMAL});
    p.set<int32_t>(OWN_RANGE, {RANGE_OFF});
    for (uint32_t t : {OWN_WARMER, OWN_TIME_FIRST, OWN_TIME_MOST}) p.set<int32_t>(t, {0});
    p.set<float>(OWN_APERTURE, {0});
    p.set<int32_t>(OWN_RAW, {RAW_NONE});
    p.set<int32_t>(OWN_WHITE, {0, 0, 0, 0, 0});
    p.set<int32_t>(OWN_ZEBRA, {0});
    for (uint32_t t : {OWN_FLASH_SLOW, OWN_FLASH_MORE}) p.set<int32_t>(t, {0});
    for (uint32_t t : {OWN_FOCUS_ON, OWN_FOCUS_EARLY, OWN_FOCUS_BY, OWN_LOCK_ON}) p.set<int32_t>(t, {0});
    for (uint32_t t : {OWN_BUTTON, OWN_PRESS}) p.set<int32_t>(t, {0});
    p.bytes(ANDROID_CONTROL_AE_LOCK, {0});
    p.bytes(ANDROID_CONTROL_AE_ANTIBANDING_MODE, {ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO});
    p.bytes(ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER, {ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE});
    p.set<int32_t>(ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION, {0});
    p.set<int32_t>(ANDROID_CONTROL_AE_TARGET_FPS_RANGE, {5, 15});
    p.bytes(ANDROID_CONTROL_AF_MODE, {!(about.able & ABLE_FOCUS) || type == RequestTemplate::MANUAL ? ANDROID_CONTROL_AF_MODE_OFF : ANDROID_CONTROL_AF_MODE_CONTINUOUS_PICTURE});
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
    p.set<float>(ANDROID_LENS_FOCAL_LENGTH, {about.focal_least / 10.f});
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
    enum { ANSWERS = 64 };
    struct { unsigned order, photo; } answers[ANSWERS] = {};
    unsigned heard = 0;
    std::mutex answers_lock;

    // Sleeps while a number of the camera program is "is". That one wakes us when it changes. 20 ms at most, for what else the caller waits for.
    static void sleep_while(volatile unsigned& number, unsigned is) {
        timespec most = {0, 20000000};
        syscall(__NR_futex, &number, FUTEX_WAIT, is, &most, nullptr, 0);
    }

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
        heard = shared->orders_heard;
        return true;
    }
    void wish(const live_wish& w, const live_ready& r) {
        if (!memcmp(&w, const_cast<live_wish*>(&shared->asked), sizeof w) && !memcmp(&r, const_cast<live_ready*>(&shared->ready), sizeof r)) return;
        unsigned number = shared->asks;
        shared->asks = ++number | 1;
        std::atomic_thread_fence(std::memory_order_seq_cst);
        memcpy(const_cast<live_wish*>(&shared->asked), &w, sizeof w);
        memcpy(const_cast<live_ready*>(&shared->ready), &r, sizeof r);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        shared->asks = (number | 1) + 1;
    }
    live_wish wished() {
        live_wish w;
        memcpy(&w, const_cast<live_wish*>(&shared->asked), sizeof w);
        return w;
    }
    live_state state() {
        live_state s;
        memcpy(&s, const_cast<live_state*>(&shared->state), sizeof s);
        return s;
    }
    // Waits for a picture that is newer than "last". Gives up after a while and returns the one there is, and at once if somebody behind this one is in a hurry or the camera takes a photo or has one to look at.
    const uint8_t* picture(unsigned& last, const std::atomic<int>& hurried) {
        shared->wanted++;
        int64_t end = now() + 500000000;
        for (unsigned began = shared->photo_began, shown = shared->shown; shared->newest == last && !hurried && shared->photo_began == began && shared->shown == shown && now() < end;) sleep_while(shared->newest, last);
        last = shared->newest;
        std::atomic_thread_fence(std::memory_order_acquire);
        return last ? reinterpret_cast<uint8_t*>(shared) + LIVE_START + size_t(shared->width) * shared->height * 2 * (last % LIVE_PICTURES) : nullptr;
    }
    // Whoever waits in picture() looks again whether somebody is in a hurry.
    void hurry() { syscall(__NR_futex, &shared->newest, FUTEX_WAKE, 100, nullptr, nullptr, 0); }
    // The photo that the button took for this press, before Android asked for it. 0: none
    unsigned taken_for(unsigned press) {
        for (unsigned i = 0, n = shared->photo_wanted; press && n && i < LIVE_PHOTOS; i++, n--) if (shared->press[n % LIVE_PHOTOS] == press) return n;
        return 0;
    }
    // The presses with a photo that Android has not asked for. If it has, but the camera program is still busy with a long exposure, a second order would be a second photo.
    void unclaimed(int32_t* to) {
        unsigned heard = shared->orders_heard;
        std::atomic_thread_fence(std::memory_order_seq_cst);
        for (int i = 0; i < LIVE_PHOTOS; i++) to[i] = shared->press[i];
        for (unsigned k = shared->orders; int(k - heard) > 0; k--) std::replace(to, to + LIVE_PHOTOS, int32_t(shared->order[k % LIVE_PHOTOS].press), 0);
    }
    bool room(unsigned press) {
        unsigned waiting = shared->orders - shared->orders_heard;
        return waiting < LIVE_PHOTOS && (taken_for(press) || shared->photo_wanted + waiting - shared->photo_done < LIVE_PHOTOS);
    }
    // The number of the photo that an order has become, or 0 as long as the camera program has not heard it. It has room for the last few answers only, so they are noted here.
    unsigned number(unsigned order) {
        std::lock_guard<std::mutex> l(answers_lock);
        unsigned now = shared->orders_heard;
        if (int(now - heard) < 0) heard = now;  // it has begun again
        std::atomic_thread_fence(std::memory_order_acquire);
        while (heard != now) heard++, answers[heard % ANSWERS] = {heard, shared->order_photo[heard % LIVE_PHOTOS]};
        return answers[order % ANSWERS].order == order ? answers[order % ANSWERS].photo : 0;
    }
    // Asks for a photo, or for the one that was taken for this press (initramfs/trigger.h). Returns the number of the order, or 0. The camera takes it while the files of the photos before it are still made. Android has a
    // buffer for each photo that it asks for, LIVE_PHOTOS in all, so there is a place for it, unless an app has gone and left photos behind.
    unsigned ask(const live_wish& w, unsigned press, const std::atomic<bool>& stop) {
        while (!room(press)) {
            if (stop) return 0;
            shared->wanted++;
            usleep(10000);
        }
        if (unsigned n = taken_for(press)) {  // what Android asks for now should be what it had told before
            live_wish is;
            memcpy(&is, const_cast<live_wish*>(&shared->photo[n % LIVE_PHOTOS]), sizeof is);
            is.hold = w.hold, is.zoom = w.zoom, is.focus_start = w.focus_start, is.focus_stop = w.focus_stop;
            const int *a = reinterpret_cast<const int*>(&is), *b = reinterpret_cast<const int*>(&w);
            for (unsigned i = 0; i < sizeof is / 4; i++) if (a[i] != b[i]) SAY("photo %u has another setting than Android wants: number %u is %d, not %d", n, i, a[i], b[i]);
        }
        unsigned order = shared->orders + 1;
        number(order - 1);  // the answer to this one takes the place of an older answer
        memcpy(const_cast<live_wish*>(&shared->order[order % LIVE_PHOTOS].wish), &w, sizeof w);
        shared->order[order % LIVE_PHOTOS].press = press;
        std::atomic_thread_fence(std::memory_order_seq_cst);
        shared->orders = order;
        return order;
    }
    // Waits for its file. Returns the size of the JPEG, or a negative number.
    int photo(unsigned order, uint8_t* to, int room, const std::atomic<bool>& stop) {
        unsigned number = 0;
        int got = photo(order, number, to, room, stop);
        if (number) shared->fetched[number % LIVE_PHOTOS] = number;
        return got;
    }
    int photo(unsigned order, unsigned& number, uint8_t* to, int room, const std::atomic<bool>& stop) {
        int64_t end = now() + 90000000000ll;
        for (unsigned done; done = shared->photo_done, !(number = number ? number : this->number(order)) || int(done - number) < 0;) {
            if (!order || stop || now() > end) return -1;
            shared->wanted++;
            sleep_while(shared->photo_done, done);
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        if (shared->photo_error[number % LIVE_PHOTOS] == number) return -1;
        int fd = ::open(file(number).c_str(), O_RDONLY | O_CLOEXEC), got = 0;
        if (fd < 0) return -1;
        for (ssize_t n; got < room && (n = read(fd, to + got, room - got)) > 0;) got += n;
        close(fd);
        if (int raw = shared->photo[number % LIVE_PHOTOS].raw) {  // A note for our app, behind the end of the picture: what it has asked for, and which file is the raw picture. The app takes that itself, because no buffer of Android has room for it
            const uint8_t note[] = {'R', 'A', 'W', uint8_t('0' + raw), uint8_t('0' + number % LIVE_PHOTOS)};
            if (got + int(sizeof note) >= room) return -1;
            memcpy(to + got, note, sizeof note);
            got += sizeof note;
        }
        return got && got < room ? got : -1;
    }
    static std::string file(unsigned number) { return FOLDER "photo-" + std::to_string(number % LIVE_PHOTOS) + ".jpg"; }
    unsigned taken() { return shared->photo_taken; }
    unsigned began() { return shared->photo_began; }
};
static Hardware hardware;
static_assert(sizeof(live_shared) <= LIVE_START);
#include "film.h"

// What an app asks for, in the camera program's words

struct Settings {
    const camera_metadata_t* m;
    template <class T> const T* all(uint32_t tag, size_t least = 1) const {
        camera_metadata_ro_entry_t e;
        return find_camera_metadata_ro_entry(m, tag, &e) || e.count < least ? nullptr : reinterpret_cast<const T*>(e.data.u8);
    }
    template <class T> T get(uint32_t tag, T otherwise) const {
        const T* v = all<T>(tag);
        return v ? *v : otherwise;
    }
};

// Android counts in pixels of the photo, the camera program in thousandths of live view, which shows less of the height.
struct Region { bool given = false; unsigned x = 500, y = 500, size = 0, high_size = 0; };
static Region region(const Settings& s, uint32_t tag, const live_shared& live) {
    const int32_t* r = s.all<int32_t>(tag, 5);
    if (!r || !r[4] || r[2] <= r[0] || r[3] <= r[1]) return {};
    auto part = [](int64_t v, int of) { return unsigned(std::min<int64_t>(std::max<int64_t>(v * 1000 / of, 0), 1000)); };
    int high = PHOTO_WIDTH * live.shape_height / live.shape_width;
    return {true, part((int64_t(r[0]) + r[2]) / 2, PHOTO_WIDTH), part((int64_t(r[1]) + r[3]) / 2 - (PHOTO_HEIGHT - high) / 2, high), part(r[2] - r[0], PHOTO_WIDTH), part(r[3] - r[1], high)};
}

static live_wish wish_of(const Settings& s, const live_wish& before, const live_shared& live) {
    live_wish w = {};
    int all = s.get<uint8_t>(ANDROID_CONTROL_MODE, ANDROID_CONTROL_MODE_AUTO), light = s.get<uint8_t>(ANDROID_CONTROL_AE_MODE, ANDROID_CONTROL_AE_MODE_ON), white = s.get<uint8_t>(ANDROID_CONTROL_AWB_MODE, ANDROID_CONTROL_AWB_MODE_AUTO);
    int focus = s.get<uint8_t>(ANDROID_CONTROL_AF_MODE, ANDROID_CONTROL_AF_MODE_OFF), trigger = s.get<uint8_t>(ANDROID_CONTROL_AF_TRIGGER, ANDROID_CONTROL_AF_TRIGGER_IDLE);
    if (all == ANDROID_CONTROL_MODE_OFF || light == ANDROID_CONTROL_AE_MODE_OFF) {
        w.time_us = std::max<int64_t>(s.get<int64_t>(ANDROID_SENSOR_EXPOSURE_TIME, 20000000) / 1000, 1);
        w.iso = std::max(s.get<int32_t>(ANDROID_SENSOR_SENSITIVITY, 400), 100);
        w.aperture = s.get<float>(ANDROID_LENS_APERTURE, 0) * 100 + .5f;
    } else {
        w.time_us = s.get<int64_t>(OWN_TIME, 0) / 1000;
        w.iso = s.get<int32_t>(OWN_ISO, 0);
        w.aperture = s.get<float>(OWN_APERTURE, 0) * 100 + .5f;
        w.brighter = std::min(std::max(s.get<int32_t>(ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION, 0), -2 * MOST_STEPS), +2 * MOST_STEPS);  // a bracket goes on from there
        if (s.get<uint8_t>(ANDROID_CONTROL_AE_LOCK, 0)) w.hold |= HOLD_EXPOSURE;
    }
    bool single = s.get<uint8_t>(ANDROID_FLASH_MODE, ANDROID_FLASH_MODE_OFF) == ANDROID_FLASH_MODE_SINGLE;
    w.flash = single || light == ANDROID_CONTROL_AE_MODE_ON_ALWAYS_FLASH ? FLASH_ALWAYS : light == ANDROID_CONTROL_AE_MODE_ON_AUTO_FLASH ? FLASH_IF_DARK : FLASH_NEVER;
    if (w.flash == FLASH_ALWAYS && s.get<int32_t>(OWN_FLASH_SLOW, 0)) w.flash = FLASH_SLOW;
    w.flash_more = std::clamp(s.get<int32_t>(OWN_FLASH_MORE, 0), -6, 6);

    for (auto& l : LAMPS) if (l.mode == white) w.kelvin = l.kelvin;
    if (int k = s.get<int32_t>(OWN_KELVIN, 0)) w.kelvin = k;
    if (auto v = s.all<int32_t>(OWN_WHITE, 5)) {
        if (v[0] > 0 && v[1] > 0) w.white_red = v[0], w.white_blue = v[1];
        w.white_amber = std::clamp(v[2], -9, 9), w.white_green = std::clamp(v[3], -9, 9), w.white_measure = v[4];
    }
    if (const int32_t* l = s.all<int32_t>(OWN_LOOK, 5)) w.style = l[0], w.contrast = l[1], w.saturation = l[2], w.sharpness = l[3], w.effect = l[4];
    if (s.get<uint8_t>(ANDROID_CONTROL_AWB_LOCK, 0) || white == ANDROID_CONTROL_AWB_MODE_OFF) w.hold |= HOLD_WHITE;

    Region light_at = region(s, ANDROID_CONTROL_AE_REGIONS, live), focus_at = region(s, ANDROID_CONTROL_AF_REGIONS, live);
    w.metering = light_at.given ? int(METER_SPOT) : s.get<int32_t>(OWN_METERING, METER_ALL);
    w.spot_x = light_at.x, w.spot_y = light_at.y;
    w.iso_least = s.get<int32_t>(OWN_ISO_LEAST, 0);
    w.iso_most = s.get<int32_t>(OWN_ISO_MOST, 0);
    w.noise = s.get<int32_t>(OWN_NOISE, NOISE_NORMAL);
    w.range = s.get<int32_t>(OWN_RANGE, RANGE_OFF);
    w.focus = all == ANDROID_CONTROL_MODE_OFF || focus == ANDROID_CONTROL_AF_MODE_OFF ? FOCUS_BY_HAND : focus == ANDROID_CONTROL_AF_MODE_AUTO ? FOCUS_ONCE : FOCUS_FOLLOW;
    w.distance = std::max(s.get<float>(ANDROID_LENS_FOCUS_DISTANCE, 0), 0.f) * 1000 + .5f;
    w.focus_x = focus_at.x, w.focus_y = focus_at.y, w.focus_size = focus_at.size;
    w.focus_start = before.focus_start + (trigger == ANDROID_CONTROL_AF_TRIGGER_START);
    w.focus_stop = before.focus_stop + (trigger == ANDROID_CONTROL_AF_TRIGGER_CANCEL);
    w.focus_high = focus_at.high_size;
    w.focus_on = s.get<int32_t>(OWN_FOCUS_ON, 0);
    w.focus_early = s.get<int32_t>(OWN_FOCUS_EARLY, 0);
    w.faces = s.get<uint8_t>(ANDROID_STATISTICS_FACE_DETECT_MODE, ANDROID_STATISTICS_FACE_DETECT_MODE_OFF) != ANDROID_STATISTICS_FACE_DETECT_MODE_OFF;
    int lock = s.get<int32_t>(OWN_LOCK_ON, 0);  // a number << 24, across << 12, down
    w.lock = lock >> 24, w.lock_x = lock >> 12 & 0xfff, w.lock_y = lock & 0xfff;
    w.focus_by = s.get<int32_t>(OWN_FOCUS_BY, 0);
    w.zoom = s.get<int32_t>(OWN_ZOOM, 0);
    w.lines = s.get<int32_t>(OWN_LINES, 0);
    w.half = s.get<int32_t>(OWN_HALF, 0);
    w.warmer = s.get<int32_t>(OWN_WARMER, 0);
    w.time_first = s.get<int32_t>(OWN_TIME_FIRST, 0), w.time_most = s.get<int32_t>(OWN_TIME_MOST, 0);
    int closer = s.get<int32_t>(OWN_CLOSER, 0);  // how much << 24, across << 12, down
    w.closer = closer >> 24, w.closer_x = closer >> 12 & 0xfff, w.closer_y = closer & 0xfff;
    w.quality = s.get<uint8_t>(ANDROID_JPEG_QUALITY, 95);
    w.raw = s.get<int32_t>(OWN_RAW, RAW_NONE);
    return w;
}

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

// Line y of live view, with its look if it has one. Then it stays there until the next call.
static const uint8_t* line_of(const uint8_t* from, int width, int height, int y, const style* look) {
    return look ? reinterpret_cast<const uint8_t*>(style_live(look, reinterpret_cast<const uint32_t*>(from), width, height, y)) : from + y * width * 2;
}

// peaking: 0, or a limit << 24 and the colour of sharp edges as blue, green, red. Only for our own app, whose picture needs no scaling. The edges are those of the picture without its look.
// zebra: 0, or how bright a point is that gets stripes. With a look, its brightness counts: that is how bright the photo gets.
static void to_rgba(const uint8_t* from, int from_width, int from_height, const Cut& c, uint8_t* to, int stride, uint32_t peaking, uint32_t zebra, const style* look) {
    for (int j = 0; j < c.height; j++) {
        uint32_t* out = reinterpret_cast<uint32_t*>(to) + j * stride;
        if (j && c.y[j] == c.y[j - 1]) {
            memcpy(out, out - stride, c.width * 4);
            continue;
        }
        const uint8_t* row = line_of(from, from_width, from_height, c.y[j], look);
        if (c.whole) {
            const uint32_t *pairs = reinterpret_cast<const uint32_t*>(from + c.y[j] * from_width * 2) + c.x[0] / 2, *shown = reinterpret_cast<const uint32_t*>(row) + c.x[0] / 2;
            colour_line(out, shown, c.width);
            if (zebra) zebra_line(out, shown, c.width, zebra, j);
            if (peaking >> 24 && c.y[j] && c.y[j] < from_height - 1) peak_line(out, pairs, from_width, c.width, peaking >> 24, peaking | 0xff000000u);
            continue;
        }
        for (int i = 0; i < c.width; i++) {
            const uint8_t* pair = row + (c.x[i] & ~1) * 2;
            int y = row[c.x[i] * 2 + 1], u = pair[0] - 128, v = pair[2] - 128;
            out[i] = clamp(y + (v * 359 >> 8)) | clamp(y - (u * 88 + v * 183 >> 8)) << 8 | clamp(y + (u * 454 >> 8)) << 16 | 0xff000000u;
        }
    }
}

static void to_yuv(const uint8_t* from, int from_width, int from_height, const Cut& c, uint8_t* to, int stride, int full_height, const style* look) {
    uint8_t *u = to + stride * full_height, *v = u + stride / 2 * ((full_height + 1) / 2);
    for (int j = 0; j < c.height; j++) {
        const uint8_t* row = line_of(from, from_width, from_height, c.y[j], look);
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
        unsigned photo = 0;  // the number of its order for the camera program
        live_wish wish{};
        bool told = false, finger = false;  // told: the camera program knows the wish, and about the photo
        bool hurry = false;  // a photo or an order for the focus. The pictures before it go without waiting for the camera
    };
    std::shared_ptr<ICameraDeviceCallback> android;
    std::mutex lock;
    std::condition_variable news;
    std::deque<Work> queue, photos;
    bool busy = false, saving = false;
    std::atomic<bool> ended{false}, flushing{false};
    std::atomic<int> hurried{0};  // so many are in the queue
    std::map<std::pair<int, int64_t>, std::shared_ptr<Mapped>> buffers;
    std::vector<uint8_t> settings;
    live_wish wished;
    std::thread worker, saver;
    unsigned last = 0, dark = 0;  // the newest picture of live view, and the one that a photo came after
    bool finger = false;
    int untold = 0;  // so many in the queue, and the one that is served, have told nothing yet. Meanwhile "wished" and "finger" belong to the worker
    std::deque<unsigned> ordered;  // the photos of this session that may still need the sensor
    int over = 0;  // and so many need it no more
    std::mutex counting;
    live_ready button{};  // belongs to whom "wished" does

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
    // Android's words for the focus depend on who started it: the camera by itself, or somebody's finger.
    // The shutter button is faster than Android ("ahead"). The state counts all searches, Android only its own.
    int focus_state(const live_wish& w, const live_state& is, bool finger) {
        const live_shared& live = hardware.about();
        bool ahead = live.ahead;
        if (w.focus == FOCUS_BY_HAND) return ANDROID_CONTROL_AF_STATE_INACTIVE;
        if (finger || ahead) {
            if ((!ahead && live.start_heard != w.focus_start) || is.focus_number != live.wish.focus_start || is.focus == FOCUS_SEARCHES) return ANDROID_CONTROL_AF_STATE_ACTIVE_SCAN;
            return is.focus == FOCUS_SHARP ? ANDROID_CONTROL_AF_STATE_FOCUSED_LOCKED : ANDROID_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED;
        }
        if (w.focus == FOCUS_ONCE) return ANDROID_CONTROL_AF_STATE_INACTIVE;
        return is.focus == FOCUS_SEARCHES ? ANDROID_CONTROL_AF_STATE_PASSIVE_SCAN : is.focus == FOCUS_SHARP ? ANDROID_CONTROL_AF_STATE_PASSIVE_FOCUSED : ANDROID_CONTROL_AF_STATE_PASSIVE_UNFOCUSED;
    }
    // For our own app the number of the face that counts, 0 for none, then each one's middle and width in thousandths of live view. For other apps Android's rectangles, in pixels of the photo.
    void faces(Metadata& m, const live_state& is) {
        int32_t own[1 + 3 * LIVE_FACES] = {int32_t(is.face_main)}, frames[4 * LIVE_FACES];
        uint8_t sure[LIVE_FACES];
        int n = std::min(is.faces, unsigned(LIVE_FACES)), high = PHOTO_WIDTH * hardware.about().shape_height / hardware.about().shape_width;
        for (int i = 0; i < n; i++) {
            const live_face& f = is.face[i];
            int x = f.x * PHOTO_WIDTH / 1000, y = (PHOTO_HEIGHT - high) / 2 + int(f.y) * high / 1000, half = f.size * PHOTO_WIDTH / 2000;
            own[1 + 3 * i] = f.x, own[2 + 3 * i] = f.y, own[3 + 3 * i] = f.size;
            frames[4 * i] = std::max(x - half, 0), frames[4 * i + 1] = std::max(y - half, 0), frames[4 * i + 2] = std::min(x + half, PHOTO_WIDTH), frames[4 * i + 3] = std::min(y + half, PHOTO_HEIGHT);
            sure[i] = 100;
        }
        m.put(OWN_FACES, own, 1 + 3 * n);
        m.set<int32_t>(OWN_LOCKED, {int32_t(is.lock), int32_t(is.locked.x), int32_t(is.locked.y), int32_t(is.locked.size)});
        if (n) m.put(ANDROID_STATISTICS_FACE_RECTANGLES, frames, 4 * n), m.put(ANDROID_STATISTICS_FACE_SCORES, sure, n);
    }
    // How many photos of this session are this one or older
    int photos_until(unsigned number) {
        std::lock_guard<std::mutex> l(counting);
        unsigned n, taken = hardware.taken();
        while (!ordered.empty() && (n = hardware.number(ordered.front())) && int(taken - n) >= 0) ordered.pop_front(), over++;
        return over + std::count_if(ordered.begin(), ordered.end(), [&](unsigned o) { unsigned n = hardware.number(o); return n && int(number - n) >= 0; });
    }
    // Whoever begins and whoever goes: the button does nothing by itself, and the focus is let go.
    void let_go() {
        wished.focus_stop++;
        button = {};
        hardware.wish(wished, button);
    }
    static bool is_photo(const Work::Out& o) { return o.to && o.to->format == HAL_PIXEL_FORMAT_BLOB; }
    static bool only_photo(const Work& w) { return std::all_of(w.outs.begin(), w.outs.end(), is_photo); }
    // The camera program hears what this request wants. early: it has just arrived, and up to three pictures of live view are still to be made before it. The camera need not wait for them. But then a wish could take the place
    // of the one before it unseen, and the end of a search for the focus must not come together with its beginning. So that one waits for its turn, as does a photo for which there is no room yet. Returns whether it is done.
    bool tell(Work& w, bool early) {
        Settings settings{reinterpret_cast<const camera_metadata_t*>(w.settings.data())};
        live_wish wish = wish_of(settings, wished, hardware.about());
        unsigned press = settings.get<int32_t>(OWN_PRESS, 0);
        bool photo = std::any_of(w.outs.begin(), w.outs.end(), [](auto& o) { return is_photo(o) && o.to->at; });
        if (early && (wish.focus_stop != wished.focus_stop || (photo && !hardware.room(press)))) return false;
        if (!only_photo(w)) {  // the photo has settings of its own, and live view keeps the ones it has
            if (wish.focus_start != wished.focus_start) finger = true;
            else if (wish.focus_stop != wished.focus_stop || wish.focus != wished.focus) finger = false;
            if (wish.focus_start != wished.focus_start) button.start_press = press;
            if (wish.focus_stop != wished.focus_stop) button.stop_press = press;
            const int32_t* b = settings.all<int32_t>(OWN_BUTTON, 3);
            button.armed = b ? b[0] : 0, button.hold = b ? b[1] : 0, button.seen = b ? b[2] : 0;
            hardware.wish(wished = wish, button);
        }
        w.wish = wish;
        w.finger = finger;
        if (photo) w.photo = hardware.ask(wish, press, flushing);
        if (w.photo) {
            std::lock_guard<std::mutex> l(counting);
            ordered.push_back(w.photo);
        }
        return w.told = true;
    }
    void serve(Work& w) {
        const camera_metadata_t* asked = reinterpret_cast<const camera_metadata_t*>(w.settings.data());
        Settings settings{asked};
        const live_wish& wish = w.wish;
        const bool only_photo = this->only_photo(w), ours = settings.all<int32_t>(OWN_BUTTON, 3);
        const uint8_t* picture = only_photo ? nullptr : hardware.picture(last, hurried);
        live_state is = hardware.state();
        if (picture && hardware.began() != hardware.taken()) dark = last;
        const bool closed = ours && dark && dark == last;  // our app shows nothing from the beginning of a photo to the next picture. It would hear of it too late to do that itself
        style tables;
        const style* look = picture && style_make(&tables, &wish) ? &tables : nullptr;
        if (look) style_bars(look, is.bars);
        if (wish.closer > 1) tables.corners = 0;  // a part of the picture has no corners
        int64_t time = now();
        NotifyMsg shutter;
        shutter.set<NotifyMsg::shutter>(ShutterMsg{w.number, time, time});
        android->notify({shutter});

        Metadata m;
        append_camera_metadata(m.m, asked);
        bool manual = wish.time_us && wish.iso, dark = wish.flash == FLASH_IF_DARK && is.photo_iso >= 800;
        m.bytes(ANDROID_CONTROL_AE_STATE, {manual ? ANDROID_CONTROL_AE_STATE_INACTIVE : wish.hold & HOLD_EXPOSURE ? ANDROID_CONTROL_AE_STATE_LOCKED : !is.settled ? ANDROID_CONTROL_AE_STATE_SEARCHING
                                         : dark ? ANDROID_CONTROL_AE_STATE_FLASH_REQUIRED : ANDROID_CONTROL_AE_STATE_CONVERGED});
        m.bytes(ANDROID_CONTROL_AF_STATE, {focus_state(wish, is, w.finger)});
        m.bytes(ANDROID_CONTROL_AWB_STATE, {wish.hold & HOLD_WHITE ? ANDROID_CONTROL_AWB_STATE_LOCKED : wish.kelvin || wish.white_red ? ANDROID_CONTROL_AWB_STATE_INACTIVE : ANDROID_CONTROL_AWB_STATE_CONVERGED});
        m.bytes(ANDROID_FLASH_STATE, {!(hardware.about().able & ABLE_FLASH) ? ANDROID_FLASH_STATE_UNAVAILABLE : is.flash_ready == FLASH_IS_READY ? ANDROID_FLASH_STATE_READY : ANDROID_FLASH_STATE_CHARGING});
        m.set<float>(ANDROID_LENS_APERTURE, {is.aperture / 100.f});
        m.set<float>(ANDROID_LENS_FOCUS_DISTANCE, {dioptres(is.distance)});
        m.bytes(ANDROID_LENS_STATE, {is.focus == FOCUS_SEARCHES ? ANDROID_LENS_STATE_MOVING : ANDROID_LENS_STATE_STATIONARY});
        m.set<int64_t>(OWN_PHOTO_TIME, {is.photo_us * 1000ll});
        m.set<int32_t>(OWN_PHOTO_ISO, {int32_t(is.photo_iso)});
        m.set<float>(OWN_PHOTO_APERTURE, {is.photo_aperture / 100.f});
        m.set<int32_t>(OWN_OFF, {is.off});
        m.set<int32_t>(OWN_TAKEN, {photos_until(hardware.taken()), photos_until(hardware.began())});
        m.set<int32_t>(OWN_MOVING, {int32_t(is.moving)});
        m.set<int32_t>(OWN_BACKLIT, {is.backlit});
        m.set<int32_t>(OWN_WHITE_MEASURED, {int32_t(is.white_measured), int32_t(is.white_red), int32_t(is.white_blue)});
        m.set<float>(OWN_FOCAL, {is.focal / 10.f});
        m.set<int32_t>(OWN_FLASH_READY, {int32_t(is.flash_ready)});
        m.set<int32_t>(OWN_FOCUS_WINDOWS, {int32_t(is.focus_windows)});
        m.put(OWN_BARS, is.bars, LIVE_BARS);
        faces(m, is);
        int32_t presses[LIVE_PHOTOS];
        hardware.unclaimed(presses);
        m.put(OWN_PRESSED, presses, LIVE_PHOTOS);
        m.set<int32_t>(OWN_SHOWN, {int32_t(hardware.about().shown)});
        m.bytes(ANDROID_REQUEST_PIPELINE_DEPTH, {4});
        m.set<int64_t>(ANDROID_SENSOR_TIMESTAMP, {time});
        m.set<int64_t>(ANDROID_SENSOR_EXPOSURE_TIME, {is.exposure_us * 1000ll});
        m.set<int32_t>(ANDROID_SENSOR_SENSITIVITY, {int32_t(is.iso)});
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
                madvise(o.to->at, o.to->size, MADV_REMOVE);  // the memory of the photo that was in this buffer, until the new one comes
                std::lock_guard<std::mutex> l(lock);
                Work photo{w.number, {}, {}, w.photo};
                photo.outs.push_back(std::move(o));
                photos.push_back(std::move(photo));
                news.notify_all();
                continue;  // its buffer follows later, the preview goes on
            }
            good = good && picture;
            if (good) {
                Cut c(hardware.about(), o.to->width, o.to->height);
                if (closed && o.to->format != HAL_PIXEL_FORMAT_YCbCr_420_888) std::fill_n(reinterpret_cast<uint32_t*>(o.to->at), size_t(o.to->stride) * o.to->height, 0xff000000u);
                else if (o.to->format == HAL_PIXEL_FORMAT_YCbCr_420_888) to_yuv(picture, hardware.about().width, hardware.about().height, c, o.to->at, o.to->stride, o.to->height, look);
                else to_rgba(picture, hardware.about().width, hardware.about().height, c, o.to->at, o.to->stride, settings.get<int32_t>(OWN_PEAKING, 0), settings.get<int32_t>(OWN_ZEBRA, 0), look);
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
        CameraBlob end{CameraBlobId::JPEG, flushing ? -1 : hardware.photo(w.photo, o.to->at, o.to->size - int(sizeof(CameraBlob)), flushing)};
        bool good = end.blobSizeBytes > 0;
        if (good) memcpy(o.to->at + o.to->width - sizeof end, &end, sizeof end);  // Android looks for it at the end of the width it asked for
        else error(w.number, o.stream, ErrorCode::ERROR_BUFFER);
        SAY("photo %u: %d bytes after %lld ms", hardware.number(w.photo), end.blobSizeBytes, (long long)(now() - start) / 1000000);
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
            bool drop = ended || flushing, told = w.told;
            hurried -= w.hurry;
            l.unlock();
            if (!drop && !told) tell(w, false);
            if (!told) {
                l.lock();
                untold--;
                l.unlock();
            }
            if (drop) give_back(w); else serve(w);
            l.lock();
        }
    }

  public:
    explicit Session(std::shared_ptr<ICameraDeviceCallback> callback) : android(std::move(callback)), wished(hardware.wished()), worker([this] { run(); }), saver([this] { run_photos(); }) { let_go(); }
    ~Session() { end(); }
    void end() {
        {
            std::lock_guard<std::mutex> l(lock);
            ended = flushing = true;
            news.notify_all();
        }
        if (worker.joinable()) worker.join();
        if (saver.joinable()) saver.join();
        else return;
        let_go();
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
            h.maxBuffers = blob ? LIVE_PHOTOS : 3;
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
        if (type == RequestTemplate::ZERO_SHUTTER_LAG) return refuse(Status::ILLEGAL_ARGUMENT);
        *out = defaults(type, hardware.about());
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
            if (untold || flushing || !tell(w, true)) untold++;
            w.hurry = std::any_of(w.outs.begin(), w.outs.end(), is_photo)
                || Settings{reinterpret_cast<const camera_metadata_t*>(w.settings.data())}.get<uint8_t>(ANDROID_CONTROL_AF_TRIGGER, ANDROID_CONTROL_AF_TRIGGER_IDLE) != ANDROID_CONTROL_AF_TRIGGER_IDLE;
            hurried += w.hurry;
            if (w.hurry) hardware.hurry();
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
        for (int s = 0; !hardware.open() && s < 20; s++) sleep(1);  // Android asks once, when it starts, and keeps the answer
        if (!hardware.open()) return refuse(Status::INTERNAL_ERROR);
        *out = properties(hardware.about());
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
    ScopedAStatus getVendorTags(std::vector<VendorTagSection>* out) override {
        VendorTagSection s;
        s.sectionName = OWN_SECTION;
        for (uint32_t t = OWN_TIME; t < OWN_END; t++) {
            VendorTag v;
            v.tagId = int32_t(t), v.tagName = OWN[t - OWN_TIME].name, v.tagType = CameraMetadataType(OWN[t - OWN_TIME].type);
            s.tags.push_back(v);
        }
        out->push_back(s);
        return ok();
    }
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
    set_camera_metadata_vendor_ops(&own_tags);
    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();
    auto provider = ndk::SharedRefBase::make<Provider>();
    int e = AServiceManager_addService(provider->asBinder().get(), "android.hardware.camera.provider.ICameraProvider/internal/0");
    SAY("service started: %d", e);
    if (e) return 1;
    std::thread([] { static Film film; film.run(); }).detach();
    ABinderProcess_joinThreadPool();
}
