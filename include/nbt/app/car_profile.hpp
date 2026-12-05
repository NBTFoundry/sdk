// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_CAR_PROFILE_HPP
#define NBT_APP_CAR_PROFILE_HPP

#include <stddef.h>

namespace nbt {
namespace app {

/* The car as its CarPlay configuration states it: the file the head unit's
 * connectivity process writes from the vehicle coding, on cars with CarPlay
 * coded only. An application reads it here, never the file itself. */
struct CarProfile {
  char path[128];        /* the file read; "" when the car has none */
  char coding[64];       /* "#Coded is:" line: "def,1280_480,touch_screen" */
  char manufacturer[32]; /* [General] Manufacturer ("BMW", "Toyota") */
  char model[48];        /* [General] Model ("J29-NBTEvo-0319") */
  char logo[48];         /* OEMIcon / OEMIconSet file: "OEM_MINI.png" */
  int width, height;     /* the first [Screen] section's size; 0 when none */
};

/* The car's file, or `path` when not NULL (tests, an override): true with
 * `out` filled, false (out cleared) when there is none. */
bool read_car_profile(CarProfile* out, const char* path = NULL);
/* The same from a file's text. Lines past the first [Screen] section's size
 * still count for the others; a field too long for its room stays empty. */
void parse_car_profile(const char* text, size_t size, CarProfile* out);

}  // namespace app
}  // namespace nbt

#endif
