/* lights.c -- stage 1: find the game's coronas, hide headlight road pools */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../config.h"
#include "lights.h"

#define CORONAS 64
#define STRIDE 80 /* aCoronas is 0x1400 bytes: 64 entries of 80 */

static const uint8_t *coronas;

void lights_patch(so_module *game) {
  static const char *car =
      "_ZN8CShadows19StoreCarLightShadowEP8CVehicleiP9RwTextureP7CVectorffffhhhf";
  if (!config.light_debug)
    return;
  if (so_try_find_addr_rx(game, "_ZN8CCoronas8aCoronasE"))
    coronas = (const uint8_t *)so_find_addr_rx(game, "_ZN8CCoronas8aCoronasE");
  if (so_try_find_addr_rx(game, car))
    *(uint32_t *)so_find_addr(game, car) = 0xD65F03C0; /* RET */
  FILE *f = fopen("lights.log", "w");
  if (f) {
    fprintf(f, "coronas %s\n", coronas ? "found" : "missing");
    fclose(f);
  }
}

void lights_frame(void) {
  static unsigned frame;
  static const uint8_t empty[STRIDE];
  /* every 150 frames (about 5 s at 30 fps), at most 60 snapshots */
  if (!config.light_debug || !coronas || ++frame % 150 || frame > 150 * 60)
    return;
  FILE *f = fopen("lights.log", "a");
  if (!f)
    return;
  fprintf(f, "--- frame %u\n", frame);
  for (int i = 0; i < CORONAS; i++) {
    const uint8_t *c = coronas + i * STRIDE;
    float p[3];
    if (!memcmp(c, empty, STRIDE))
      continue;
    memcpy(p, c, sizeof(p));
    fprintf(f, "%02d %9.1f %9.1f %7.1f |", i, p[0], p[1], p[2]);
    for (int b = 0; b < STRIDE; b++)
      fprintf(f, "%s%02x", b % 4 ? "" : " ", c[b]);
    fputc('\n', f);
  }
  fclose(f);
}
