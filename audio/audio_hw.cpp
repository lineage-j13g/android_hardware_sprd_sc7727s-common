/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Primary sound output and input on the phone's ALSA card.
 *
 * Which switch belongs to which device is in mixer_paths.xml, because the
 * wiring differs between phones.  Android resamples and mixes: there is one
 * output with 48 kHz.  The card records two channels, and Android gets one
 * or both.  Calls are not handled here, there is no modem support yet.
 *
 * Locks: a stream's own before the device's.
 */

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

#include <audio_route/audio_route.h>
#include <cutils/properties.h>
#include <cutils/str_parms.h>
#include <hardware/audio.h>
#include <hardware/hardware.h>
#include <log/log.h>
#include <system/audio.h>
#include <tinyalsa/asoundlib.h>

namespace {

constexpr unsigned int kPcm = 0;
constexpr unsigned int kChannels = 2;
constexpr unsigned int kOutRate = 48000;
/* the hardware counts in blocks of 160 */
constexpr unsigned int kOutPeriod = 960;
constexpr unsigned int kOutPeriods = 8;     /* 160 ms: the CPUs can be busy */
/* silence in front: the amplifier needs a moment, and a short click must not
 * be over before the next data comes */
constexpr unsigned int kOutLead = 2;
constexpr unsigned int kInPeriods = 4;
constexpr unsigned int kInRates[] = {8000, 16000, 32000, 48000};

struct Route {
    audio_devices_t devices;
    const char* path;
};

const Route kOutRoutes[] = {
    {AUDIO_DEVICE_OUT_SPEAKER, "speaker"},
    {AUDIO_DEVICE_OUT_EARPIECE, "earpiece"},
    {AUDIO_DEVICE_OUT_WIRED_HEADSET | AUDIO_DEVICE_OUT_WIRED_HEADPHONE, "headphones"},
};

const Route kInRoutes[] = {
    {AUDIO_DEVICE_IN_BUILTIN_MIC & ~AUDIO_DEVICE_BIT_IN, "main-mic"},
    {AUDIO_DEVICE_IN_WIRED_HEADSET & ~AUDIO_DEVICE_BIT_IN, "headset-mic"},
};

/*
 * The microphone gives a small signal on top of a constant offset.  This takes
 * away the offset and everything else below some 80 Hz, and makes the rest
 * louder.  Loud sounds get less of that, so that they are not cut off.
 */
class MicGain {
  public:
    void start(unsigned int rate) {
        mWanted = mGain = powf(10, property_get_int32("persist.vendor.audio.mic_gain", 18) / 20.0f);
        mKeep = 1 - 2 * float(M_PI) * 80 / rate;
        mBack = 1 / (0.5f * rate);
        for (Channel& c : mChannels) c = {};
        mFirst = true;
    }

    void run(int16_t* samples, size_t frames, unsigned int channels) {
        for (; frames; frames--, samples += channels) {
            float most = 0, value[kChannels];

            for (unsigned int i = 0; i < channels; i++) {
                Channel& c = mChannels[i];
                if (mFirst) c.in = samples[i];
                c.out = samples[i] - c.in + mKeep * c.out;
                c.in = samples[i];
                value[i] = c.out;
                most = std::max(most, fabsf(c.out));
            }
            mFirst = false;
            mGain += (mWanted - mGain) * mBack;
            if (most * mGain > kLimit) mGain = kLimit / most;
            for (unsigned int i = 0; i < channels; i++) samples[i] = lrintf(value[i] * mGain);
        }
    }

  private:
    static constexpr float kLimit = 30000;
    struct Channel {
        float in, out;
    } mChannels[kChannels];
    float mWanted, mGain, mKeep, mBack;
    bool mFirst;
};

struct Device {
    audio_hw_device base;
    std::mutex mutex;
    audio_route* route = nullptr;
    unsigned int card = 0;
    audio_devices_t out = AUDIO_DEVICE_NONE;    /* what is switched on now */
    audio_devices_t in = AUDIO_DEVICE_NONE;
    bool micMute = false;
    bool outOpen = false;
};

struct Out {
    audio_stream_out base;
    std::mutex mutex;
    Device* dev;
    pcm* handle = nullptr;
    audio_devices_t devices;
    uint64_t written = 0;       /* frames since it was opened */
    uint64_t standbyAt = 0;     /* the same, when it was last closed */
    unsigned int dropouts = 0;
};

struct In {
    audio_stream_in base;
    std::mutex mutex;
    Device* dev;
    pcm* handle = nullptr;
    audio_devices_t devices;
    unsigned int rate;
    unsigned int channels;
    unsigned int period;
    int64_t frames = 0;
    std::vector<int16_t> buffer;
    MicGain gain;
};

/* ---- switches ---- */

/* The device's lock is held.  Each path is switched off before the next is on,
 * so that nothing plays on two outputs by accident. */
template <size_t count>
void selectRoute(Device* d, const Route (&routes)[count], audio_devices_t* current,
                 audio_devices_t wanted) {
    if (*current == wanted) return;
    for (size_t i = 0; i < count; i++)
        if ((*current & routes[i].devices) && !(wanted & routes[i].devices))
            audio_route_reset_and_update_path(d->route, routes[i].path);
    for (size_t i = 0; i < count; i++)
        if ((wanted & routes[i].devices) && !(*current & routes[i].devices))
            audio_route_apply_and_update_path(d->route, routes[i].path);
    *current = wanted;
}

void selectOut(Device* d, audio_devices_t wanted) {
    selectRoute(d, kOutRoutes, &d->out, wanted);
}

void selectIn(Device* d, audio_devices_t wanted) {
    selectRoute(d, kInRoutes, &d->in, wanted & ~AUDIO_DEVICE_BIT_IN);
}

/* "routing=2" */
bool parseRouting(const char* text, audio_devices_t* devices) {
    str_parms* parms = str_parms_create_str(text);
    char value[32];
    bool found = false;

    if (!parms) return false;
    if (str_parms_get_str(parms, AUDIO_PARAMETER_STREAM_ROUTING, value, sizeof(value)) >= 0) {
        *devices = strtoul(value, nullptr, 10);
        found = *devices != 0;
    }
    str_parms_destroy(parms);
    return found;
}

void sleepFrames(size_t frames, unsigned int rate) {
    usleep(frames * 1000000ULL / rate);
}

/* ---- output ---- */

uint32_t outRate(const audio_stream*) { return kOutRate; }
size_t outBufferSize(const audio_stream*) { return kOutPeriod * kChannels * sizeof(int16_t); }
audio_channel_mask_t outChannels(const audio_stream*) { return AUDIO_CHANNEL_OUT_STEREO; }
audio_format_t anyFormat(const audio_stream*) { return AUDIO_FORMAT_PCM_16_BIT; }
int noSetRate(audio_stream*, uint32_t) { return -ENOSYS; }
int noSetFormat(audio_stream*, audio_format_t) { return -ENOSYS; }
int noDump(const audio_stream*, int) { return 0; }
int noEffect(const audio_stream*, effect_handle_t) { return 0; }
char* noParameters(const audio_stream*, const char*) { return strdup(""); }

/* the stream's lock is held */
void outClose(Out* out) {
    if (!out->handle) return;
    pcm_close(out->handle);
    out->handle = nullptr;
    out->standbyAt = out->written;
    std::lock_guard<std::mutex> lock(out->dev->mutex);
    selectOut(out->dev, AUDIO_DEVICE_NONE);
}

int outOpen(Out* out) {
    pcm_config config = {};

    {
        std::lock_guard<std::mutex> lock(out->dev->mutex);
        selectOut(out->dev, out->devices);
    }
    config.channels = kChannels;
    config.rate = kOutRate;
    config.period_size = kOutPeriod;
    config.period_count = kOutPeriods;
    config.format = PCM_FORMAT_S16_LE;
    config.start_threshold = kOutPeriod * 2;
    out->handle = pcm_open(out->dev->card, kPcm, PCM_OUT | PCM_MONOTONIC | PCM_NORESTART,
                           &config);
    if (out->handle && pcm_is_ready(out->handle)) return 0;
    ALOGE("cannot open the output: %s", out->handle ? pcm_get_error(out->handle) : "no memory");
    if (out->handle) pcm_close(out->handle);
    out->handle = nullptr;
    std::lock_guard<std::mutex> lock(out->dev->mutex);
    selectOut(out->dev, AUDIO_DEVICE_NONE);
    return -ENODEV;
}

int outStandby(audio_stream* stream) {
    Out* out = reinterpret_cast<Out*>(stream);
    std::lock_guard<std::mutex> lock(out->mutex);

    outClose(out);
    return 0;
}

int outLead(Out* out) {
    static const int16_t silence[kOutPeriod * kOutLead * kChannels] = {};

    return pcm_write(out->handle, silence, sizeof(silence));
}

int outPut(Out* out, const void* data, size_t bytes) {
    int err = pcm_write(out->handle, data, bytes);

    if (err != -EPIPE) return err;
    /* it ran dry: nothing came for as long as the whole buffer lasts */
    ALOGW("dropout %u", ++out->dropouts);
    err = outLead(out);
    return err ? err : pcm_write(out->handle, data, bytes);
}

ssize_t outWrite(audio_stream_out* stream, const void* data, size_t bytes) {
    Out* out = reinterpret_cast<Out*>(stream);
    std::lock_guard<std::mutex> lock(out->mutex);
    size_t frames = bytes / (kChannels * sizeof(int16_t));
    int err = 0;

    if (!out->handle) {
        err = outOpen(out);
        if (!err) err = outLead(out);
    }
    if (!err) {
        err = outPut(out, data, bytes);
        if (err) {
            ALOGE("write: %s", pcm_get_error(out->handle));
            outClose(out);
        }
    }
    /* keep the pace even without a card, or the mixer would run wild */
    if (err) sleepFrames(frames, kOutRate);
    out->written += frames;
    return bytes;
}

int outSetParameters(audio_stream* stream, const char* text) {
    Out* out = reinterpret_cast<Out*>(stream);
    audio_devices_t devices;

    if (!parseRouting(text, &devices)) return 0;
    std::lock_guard<std::mutex> lock(out->mutex);
    out->devices = devices;
    if (out->handle) {
        std::lock_guard<std::mutex> devLock(out->dev->mutex);
        selectOut(out->dev, devices);
    }
    return 0;
}

uint32_t outLatency(const audio_stream_out*) {
    return kOutPeriod * kOutPeriods * 1000 / kOutRate;
}

int outVolume(audio_stream_out*, float, float) { return -ENOSYS; }

int outPresentation(const audio_stream_out* stream, uint64_t* frames, timespec* when) {
    Out* out = const_cast<Out*>(reinterpret_cast<const Out*>(stream));
    std::lock_guard<std::mutex> lock(out->mutex);
    unsigned int room;

    if (!out->handle || pcm_get_htimestamp(out->handle, &room, when)) return -ENODATA;
    int64_t waiting = (int64_t)pcm_get_buffer_size(out->handle) - room;
    int64_t played = (int64_t)out->written - waiting;
    if (played < 0) return -EINVAL;
    *frames = played;
    return 0;
}

int outRenderPosition(const audio_stream_out* stream, uint32_t* frames) {
    Out* out = const_cast<Out*>(reinterpret_cast<const Out*>(stream));
    uint64_t total;
    timespec unused;

    if (outPresentation(stream, &total, &unused)) return -ENODATA;
    std::lock_guard<std::mutex> lock(out->mutex);
    *frames = (uint32_t)(total > out->standbyAt ? total - out->standbyAt : 0);
    return 0;
}

int outNextWrite(const audio_stream_out*, int64_t*) { return -EINVAL; }

/* ---- input ---- */

uint32_t inRate(const audio_stream* stream) {
    return reinterpret_cast<const In*>(stream)->rate;
}

size_t inBufferSize(const audio_stream* stream) {
    const In* in = reinterpret_cast<const In*>(stream);
    return in->period * in->channels * sizeof(int16_t);
}

audio_channel_mask_t inChannels(const audio_stream* stream) {
    return audio_channel_in_mask_from_count(reinterpret_cast<const In*>(stream)->channels);
}

void inClose(In* in) {
    if (!in->handle) return;
    pcm_close(in->handle);
    in->handle = nullptr;
    std::lock_guard<std::mutex> lock(in->dev->mutex);
    selectIn(in->dev, AUDIO_DEVICE_NONE);
}

int inOpen(In* in) {
    pcm_config config = {};

    {
        std::lock_guard<std::mutex> lock(in->dev->mutex);
        selectIn(in->dev, in->devices);
    }
    config.channels = kChannels;
    config.rate = in->rate;
    config.period_size = in->period;
    config.period_count = kInPeriods;
    config.format = PCM_FORMAT_S16_LE;
    in->handle = pcm_open(in->dev->card, kPcm, PCM_IN | PCM_MONOTONIC, &config);
    if (in->handle && pcm_is_ready(in->handle)) {
        in->gain.start(in->rate);
        return 0;
    }
    ALOGE("cannot open the input: %s", in->handle ? pcm_get_error(in->handle) : "no memory");
    if (in->handle) pcm_close(in->handle);
    in->handle = nullptr;
    std::lock_guard<std::mutex> lock(in->dev->mutex);
    selectIn(in->dev, AUDIO_DEVICE_NONE);
    return -ENODEV;
}

int inStandby(audio_stream* stream) {
    In* in = reinterpret_cast<In*>(stream);
    std::lock_guard<std::mutex> lock(in->mutex);

    inClose(in);
    return 0;
}

ssize_t inRead(audio_stream_in* stream, void* data, size_t bytes) {
    In* in = reinterpret_cast<In*>(stream);
    std::lock_guard<std::mutex> lock(in->mutex);
    size_t frames = bytes / (in->channels * sizeof(int16_t));
    int16_t* to = static_cast<int16_t*>(data);
    int err = 0;
    bool mute;

    if (!in->handle) err = inOpen(in);
    if (!err) {
        if (in->channels == kChannels) {
            err = pcm_read(in->handle, data, bytes);
        } else {
            in->buffer.resize(frames * kChannels);
            err = pcm_read(in->handle, in->buffer.data(),
                           frames * kChannels * sizeof(int16_t));
            for (size_t i = 0; !err && i < frames; i++) to[i] = in->buffer[i * kChannels];
        }
        if (!err) in->gain.run(to, frames, in->channels);
        if (err) {
            ALOGE("read: %s", pcm_get_error(in->handle));
            inClose(in);
        }
    }
    {
        std::lock_guard<std::mutex> devLock(in->dev->mutex);
        mute = in->dev->micMute;
    }
    if (err) sleepFrames(frames, in->rate);
    if (err || mute) memset(data, 0, bytes);
    in->frames += frames;
    return bytes;
}

int inSetParameters(audio_stream* stream, const char* text) {
    In* in = reinterpret_cast<In*>(stream);
    audio_devices_t devices;

    if (!parseRouting(text, &devices)) return 0;
    std::lock_guard<std::mutex> lock(in->mutex);
    in->devices = devices;
    if (in->handle) {
        std::lock_guard<std::mutex> devLock(in->dev->mutex);
        selectIn(in->dev, devices);
    }
    return 0;
}

int inGain(audio_stream_in*, float) { return 0; }
uint32_t inLost(audio_stream_in*) { return 0; }

int inPosition(const audio_stream_in* stream, int64_t* frames, int64_t* when) {
    In* in = const_cast<In*>(reinterpret_cast<const In*>(stream));
    std::lock_guard<std::mutex> lock(in->mutex);
    unsigned int waiting;
    timespec ts;

    if (!in->handle || pcm_get_htimestamp(in->handle, &waiting, &ts)) return -ENOSYS;
    *frames = in->frames + waiting;
    *when = ts.tv_sec * 1000000000LL + ts.tv_nsec;
    return 0;
}

/* ---- device ---- */

int openOut(audio_hw_device* base, audio_io_handle_t, audio_devices_t devices, audio_output_flags_t,
            audio_config* config, audio_stream_out** result, const char*) {
    Device* d = reinterpret_cast<Device*>(base);

    if (config->sample_rate != kOutRate || config->channel_mask != AUDIO_CHANNEL_OUT_STEREO ||
        config->format != AUDIO_FORMAT_PCM_16_BIT) {
        bool anything = !config->sample_rate && !config->channel_mask;
        config->sample_rate = kOutRate;
        config->channel_mask = AUDIO_CHANNEL_OUT_STEREO;
        config->format = AUDIO_FORMAT_PCM_16_BIT;
        if (!anything) return -EINVAL;
    }
    {
        std::lock_guard<std::mutex> lock(d->mutex);
        if (d->outOpen) return -EBUSY;
        d->outOpen = true;
    }

    Out* out = new Out();
    out->dev = d;
    out->devices = devices;
    audio_stream_out& s = out->base;
    s.common.get_sample_rate = outRate;
    s.common.set_sample_rate = noSetRate;
    s.common.get_buffer_size = outBufferSize;
    s.common.get_channels = outChannels;
    s.common.get_format = anyFormat;
    s.common.set_format = noSetFormat;
    s.common.standby = outStandby;
    s.common.dump = noDump;
    s.common.set_parameters = outSetParameters;
    s.common.get_parameters = noParameters;
    s.common.add_audio_effect = noEffect;
    s.common.remove_audio_effect = noEffect;
    s.get_latency = outLatency;
    s.set_volume = outVolume;
    s.write = outWrite;
    s.get_render_position = outRenderPosition;
    s.get_next_write_timestamp = outNextWrite;
    s.get_presentation_position = outPresentation;
    *result = &s;
    return 0;
}

void closeOut(audio_hw_device* base, audio_stream_out* stream) {
    Device* d = reinterpret_cast<Device*>(base);

    outStandby(&stream->common);
    delete reinterpret_cast<Out*>(stream);
    std::lock_guard<std::mutex> lock(d->mutex);
    d->outOpen = false;
}

/* 20 ms, which is a whole number of the hardware's blocks at every rate */
unsigned int inPeriod(unsigned int rate) {
    return rate / 50;
}

bool inConfigFits(const audio_config* config) {
    unsigned int channels = audio_channel_count_from_in_mask(config->channel_mask);

    return config->format == AUDIO_FORMAT_PCM_16_BIT && (channels == 1 || channels == 2) &&
           std::find(std::begin(kInRates), std::end(kInRates), config->sample_rate) !=
                   std::end(kInRates);
}

/*
 * Also for rates that the card does not have: Android records at another one
 * and converts.  It asks for 44100 Hz when all else fails, and does not expect
 * to be turned down there: apps crash in AudioRecord.getMinBufferSize().
 */
size_t inputBufferSize(const audio_hw_device*, const audio_config* config) {
    const unsigned int channels = audio_channel_count_from_in_mask(config->channel_mask);

    if (config->format != AUDIO_FORMAT_PCM_16_BIT || !channels || config->sample_rate < 4000 ||
        config->sample_rate > 192000)
        return 0;
    return inPeriod(config->sample_rate) * channels * sizeof(int16_t);
}

int openIn(audio_hw_device* base, audio_io_handle_t, audio_devices_t devices, audio_config* config,
           audio_stream_in** result, audio_input_flags_t, const char*, audio_source_t) {
    if (!inConfigFits(config)) {
        config->sample_rate = kOutRate;
        config->channel_mask = AUDIO_CHANNEL_IN_MONO;
        config->format = AUDIO_FORMAT_PCM_16_BIT;
        return -EINVAL;
    }

    In* in = new In();
    in->dev = reinterpret_cast<Device*>(base);
    in->devices = devices;
    in->rate = config->sample_rate;
    in->channels = audio_channel_count_from_in_mask(config->channel_mask);
    in->period = inPeriod(in->rate);
    audio_stream_in& s = in->base;
    s.common.get_sample_rate = inRate;
    s.common.set_sample_rate = noSetRate;
    s.common.get_buffer_size = inBufferSize;
    s.common.get_channels = inChannels;
    s.common.get_format = anyFormat;
    s.common.set_format = noSetFormat;
    s.common.standby = inStandby;
    s.common.dump = noDump;
    s.common.set_parameters = inSetParameters;
    s.common.get_parameters = noParameters;
    s.common.add_audio_effect = noEffect;
    s.common.remove_audio_effect = noEffect;
    s.set_gain = inGain;
    s.read = inRead;
    s.get_input_frames_lost = inLost;
    s.get_capture_position = inPosition;
    *result = &s;
    return 0;
}

void closeIn(audio_hw_device*, audio_stream_in* stream) {
    inStandby(&stream->common);
    delete reinterpret_cast<In*>(stream);
}

int setMicMute(audio_hw_device* base, bool mute) {
    Device* d = reinterpret_cast<Device*>(base);
    std::lock_guard<std::mutex> lock(d->mutex);

    d->micMute = mute;
    return 0;
}

int getMicMute(const audio_hw_device* base, bool* mute) {
    Device* d = const_cast<Device*>(reinterpret_cast<const Device*>(base));
    std::lock_guard<std::mutex> lock(d->mutex);

    *mute = d->micMute;
    return 0;
}

int initCheck(const audio_hw_device*) { return 0; }
int setVoiceVolume(audio_hw_device*, float) { return 0; }
int setMasterVolume(audio_hw_device*, float) { return -ENOSYS; }
int getMasterVolume(audio_hw_device*, float*) { return -ENOSYS; }
int setMode(audio_hw_device*, audio_mode_t) { return 0; }
int setParameters(audio_hw_device*, const char*) { return 0; }
char* getParameters(const audio_hw_device*, const char*) { return strdup(""); }
int dumpDevice(const audio_hw_device*, int) { return 0; }

/* The card without a number: another one, such as a loopback, may come first */
int findCard() {
    for (unsigned int card = 0; card < 8; card++) {
        pcm_params* params = pcm_params_get(card, kPcm, PCM_OUT);
        if (params) {
            pcm_params_free(params);
            return card;
        }
    }
    return -1;
}

int closeDevice(hw_device_t* base) {
    Device* d = reinterpret_cast<Device*>(base);

    audio_route_free(d->route);
    delete d;
    return 0;
}

int openDevice(const hw_module_t* module, const char* name, hw_device_t** result) {
    if (strcmp(name, AUDIO_HARDWARE_INTERFACE)) return -EINVAL;

    /* its modules are loaded while Android starts */
    int card = -1;
    for (int i = 0; i < 50 && (card = findCard()) < 0; i++) usleep(100000);
    if (card < 0) {
        ALOGE("there is no sound card");
        return -ENODEV;
    }

    Device* d = new Device();
    d->card = card;
    d->route = audio_route_init(card, "/vendor/etc/mixer_paths.xml");
    if (!d->route) {
        ALOGE("mixer_paths.xml does not fit the sound card");
        delete d;
        return -ENODEV;
    }
    audio_hw_device& b = d->base;
    b.common.tag = HARDWARE_DEVICE_TAG;
    b.common.version = AUDIO_DEVICE_API_VERSION_2_0;
    b.common.module = const_cast<hw_module_t*>(module);
    b.common.close = closeDevice;
    b.init_check = initCheck;
    b.set_voice_volume = setVoiceVolume;
    b.set_master_volume = setMasterVolume;
    b.get_master_volume = getMasterVolume;
    b.set_mode = setMode;
    b.set_mic_mute = setMicMute;
    b.get_mic_mute = getMicMute;
    b.set_parameters = setParameters;
    b.get_parameters = getParameters;
    b.get_input_buffer_size = inputBufferSize;
    b.open_output_stream = openOut;
    b.close_output_stream = closeOut;
    b.open_input_stream = openIn;
    b.close_input_stream = closeIn;
    b.dump = dumpDevice;
    *result = &b.common;
    return 0;
}

hw_module_methods_t methods = {
    .open = openDevice,
};

}  // namespace

audio_module HAL_MODULE_INFO_SYM = {
    .common =
        {
            .tag = HARDWARE_MODULE_TAG,
            .module_api_version = AUDIO_MODULE_API_VERSION_0_1,
            .hal_api_version = HARDWARE_HAL_API_VERSION,
            .id = AUDIO_HARDWARE_MODULE_ID,
            .name = "ALSA sound for SC8830",
            .author = "The LineageOS Project",
            .methods = &methods,
        },
};
