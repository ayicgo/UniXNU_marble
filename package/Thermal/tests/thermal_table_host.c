// Host test of MarbleThermalTable.h: the tsens-v2 status arithmetic, the marble zone table and its groups.
// cc -std=c11 -Wall -Wextra -o thermal_table_host thermal_table_host.c && ./thermal_table_host
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../MarbleThermalTable.h"

static void test_status(void) {
  assert(marble_thermal_status_mc(0) == 0);
  assert(marble_thermal_status_mc(253) == 25300);
  assert(marble_thermal_status_mc(950 | MARBLE_THERMAL_STATUS_VALID | 4u << MARBLE_THERMAL_STATUS_FLAGS_SHIFT) == 95000);
  assert(marble_thermal_status_mc(0xfff) == -100);
  assert(marble_thermal_status_mc(0x800) == -204800);
  assert(marble_thermal_status_mc(0x7ff) == 204700);

  int32_t mc = 1;
  const uint32_t valid_first[3] = {300 | MARBLE_THERMAL_STATUS_VALID, 0, 0};
  assert(marble_thermal_pick(valid_first, 1, &mc) && mc == 30000);
  const uint32_t valid_last[3] = {310, 320, 330 | MARBLE_THERMAL_STATUS_VALID};
  assert(marble_thermal_pick(valid_last, 3, &mc) && mc == 33000);
  const uint32_t agree_first[3] = {410, 410, 420};
  assert(marble_thermal_pick(agree_first, 3, &mc) && mc == 41000);
  const uint32_t none[3] = {410, 420, 430};
  mc = 7;
  assert(!marble_thermal_pick(none, 3, &mc) && mc == 7);
  assert(!marble_thermal_pick(none, 1, &mc));

  assert(!marble_thermal_sensor_enabled(0, 0));
  assert(marble_thermal_sensor_enabled(MARBLE_THERMAL_CTRL_ENABLE | 1u << 3, 0));
  assert(!marble_thermal_sensor_enabled(MARBLE_THERMAL_CTRL_ENABLE | 1u << 3, 1));
  assert(!marble_thermal_sensor_enabled(0xfffffffe, 3));
}

static void test_table(void) {
  unsigned named = 0;
  for (unsigned c = 0; c < MARBLE_THERMAL_CONTROLLERS; ++c)
    for (unsigned s = 0; s < MARBLE_THERMAL_SENSORS; ++s) {
      const char *zone = marble_thermal_zone[c][s];
      assert(zone != NULL);
      if (zone[0]) named++;
      assert(marble_thermal_group(zone) < MARBLE_GROUPS);
    }
  // Every sensor of tsens0 and tsens1 is named in marble_live.dts (32 thermal-sensors references).
  assert(named == MARBLE_THERMAL_CONTROLLERS * MARBLE_THERMAL_SENSORS);
  assert(marble_thermal_tm_base[0] == 0xc263000 && marble_thermal_tm_base[1] == 0xc265000);
  assert(marble_thermal_srot_base[0] == 0xc222000 && marble_thermal_srot_base[1] == 0xc223000);
}

static void test_groups(void) {
  assert(marble_thermal_group("cpu-0-2") == MARBLE_GROUP_CPU0);
  assert(marble_thermal_group("cpu-1-8") == MARBLE_GROUP_CPU1);
  assert(marble_thermal_group("cpuss-3") == MARBLE_GROUP_CPU_LOW);
  assert(marble_thermal_group("gpuss-1") == MARBLE_GROUP_GPU);
  assert(marble_thermal_group("mdmss-2") == MARBLE_GROUP_MODEM);
  assert(marble_thermal_group("nspss-0") == MARBLE_GROUP_MODEM);
  assert(marble_thermal_group("ddr") == MARBLE_GROUP_MEM);
  assert(marble_thermal_group("video") == MARBLE_GROUP_MEM);
  assert(marble_thermal_group("aoss-0") == MARBLE_GROUP_OTHER);
  assert(marble_thermal_group("camera-0") == MARBLE_GROUP_OTHER);
  assert(marble_thermal_group("") == MARBLE_GROUP_UNNAMED);
  assert(marble_thermal_group(NULL) == MARBLE_GROUP_UNNAMED);
}

static void test_trips(void) {
  assert(MARBLE_THERMAL_CPU_PASSIVE_MC == 124000);
  assert(MARBLE_THERMAL_CPU_PASSIVE_LOW_MC == 110000);
  assert(MARBLE_THERMAL_GPU_POLL_MS == 10);
}

int main(void) {
  test_status();
  test_table();
  test_groups();
  test_trips();
  printf("Marble thermal table passed: status arithmetic, 2 controllers x 16 sensors named, group reduction, trip constants\n");
  return 0;
}
