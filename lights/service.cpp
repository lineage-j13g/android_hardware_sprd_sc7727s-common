/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The backlight of the screen, through the kernel's backlight class.  Phones
 * of this platform have neither a notification light nor lit keys.
 */

#include <string>
#include <vector>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/strings.h>
#include <android/hardware/light/2.0/ILight.h>
#include <hidl/HidlTransportSupport.h>

using android::hardware::configureRpcThreadpool;
using android::hardware::hidl_vec;
using android::hardware::joinRpcThreadpool;
using android::hardware::Return;
using android::hardware::Void;
using android::hardware::light::V2_0::ILight;
using android::hardware::light::V2_0::LightState;
using android::hardware::light::V2_0::Status;
using android::hardware::light::V2_0::Type;

namespace {

const char kBrightness[] = "/sys/class/backlight/panel/brightness";
const char kMaximum[] = "/sys/class/backlight/panel/max_brightness";

class Light : public ILight {
  public:
    Light() {
        std::string text;

        if (!android::base::ReadFileToString(kMaximum, &text) ||
            !android::base::ParseUint(android::base::Trim(text), &maximum_) || !maximum_) {
            LOG(ERROR) << "no backlight at " << kMaximum;
            maximum_ = 0;
        }
    }

    Return<Status> setLight(Type type, const LightState& state) override {
        if (type != Type::BACKLIGHT || !maximum_) return Status::LIGHT_NOT_SUPPORTED;

        /* the colour is always a grey; these are the usual weights */
        uint32_t red = state.color >> 16 & 0xff;
        uint32_t green = state.color >> 8 & 0xff;
        uint32_t blue = state.color & 0xff;
        uint32_t wanted = (77 * red + 150 * green + 29 * blue) >> 8;
        uint32_t level = wanted * maximum_ / 255;

        /* the lowest setting is dim, not off */
        if (wanted && !level) level = 1;
        if (!android::base::WriteStringToFile(std::to_string(level), kBrightness)) {
            PLOG(ERROR) << "cannot set the brightness";
            return Status::UNKNOWN;
        }
        return Status::SUCCESS;
    }

    Return<void> getSupportedTypes(getSupportedTypes_cb callback) override {
        hidl_vec<Type> types;

        if (maximum_) types = std::vector<Type>{Type::BACKLIGHT};
        callback(types);
        return Void();
    }

  private:
    uint32_t maximum_ = 0;
};

}  // namespace

int main() {
    android::sp<ILight> light = new Light();

    configureRpcThreadpool(1, true /* the caller joins */);
    if (light->registerAsService() != android::OK) {
        LOG(ERROR) << "cannot register the light service";
        return 1;
    }
    joinRpcThreadpool();
    return 1;
}
