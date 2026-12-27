/*
 * Copyright (C) 2022 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#define LOG_TAG "hwc-composition-drm-kms-plan"

#include "DrmKmsPlan.h"

#include <algorithm>

#include "drm/DrmDevice.h"
#include "drm/DrmPlane.h"
#include "utils/log.h"

namespace android {
auto DrmKmsPlan::CreateDrmKmsPlan(DrmDisplayPipeline &pipe,
                                  std::vector<DrmHwcLayer> composition)
    -> std::unique_ptr<DrmKmsPlan> {
  auto plan = std::make_unique<DrmKmsPlan>();

  auto avail_planes = pipe.GetUsablePlanes();

  /* Hardware with a fixed order: the lowest layer goes to the lowest plane.
   * Take as many planes as there are layers, the primary one first, unless
   * those cannot show them, as a video alone on the screen. */
  auto fixed_zpos = [](const std::shared_ptr<BindingOwner<DrmPlane>> &p) {
    return p->Get()->GetZPosProperty() &&
           p->Get()->GetZPosProperty().is_immutable();
  };
  if (std::all_of(avail_planes.begin(), avail_planes.end(), fixed_zpos)) {
    auto by_zpos = [](const auto &a, const auto &b) {
      return std::get<1>(a->Get()->GetZPosProperty().value()) <
             std::get<1>(b->Get()->GetZPosProperty().value());
    };
    auto fewest = avail_planes;
    fewest.resize(std::min(fewest.size(), composition.size()));
    std::stable_sort(fewest.begin(), fewest.end(), by_zpos);
    std::stable_sort(avail_planes.begin(), avail_planes.end(), by_zpos);
    if (fewest.size() == composition.size() &&
        std::equal(fewest.begin(), fewest.end(), composition.begin(),
                   [](auto &plane, auto &layer) {
                     return plane->Get()->IsValidForLayer(&layer);
                   })) {
      avail_planes = fewest;
    }
  }

  int z_pos = 0;
  for (auto &dhl : composition) {
    std::shared_ptr<BindingOwner<DrmPlane>> plane;

    /* Skip unsupported planes */
    do {
      if (avail_planes.empty()) {
        return {};
      }

      plane = *avail_planes.begin();
      avail_planes.erase(avail_planes.begin());
    } while (!plane->Get()->IsValidForLayer(&dhl));

    LayerToPlaneJoining joining = {
        .layer = std::move(dhl),
        .plane = plane,
        .z_pos = z_pos++,
    };

    plan->plan.emplace_back(std::move(joining));
  }

  return plan;
}

}  // namespace android
