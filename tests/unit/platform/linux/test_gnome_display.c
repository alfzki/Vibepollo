#define _GNU_SOURCE
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../../../packaging/linux/vibepollo-gnome-display.h"

static struct gnome_display_state *make_fixture_state(void) {
  struct gnome_display_state *state = calloc(1, sizeof(*state));
  assert(state != NULL);
  state->serial = 7u;
  state->layout_mode = 1u;
  state->has_layout_mode = true;
  state->monitor_count = 2;

  // Monitor 0: physical laptop panel eDP-1 (SDR only, enabled, primary)
  struct gnome_monitor *edp = &state->monitors[0];
  strcpy(edp->connector, "eDP-1");
  edp->enabled = true;
  edp->primary = true;
  edp->priority = 1;
  edp->x = 0;
  edp->y = 0;
  edp->scale = 1.25;
  edp->transform = 0u;
  edp->has_color_mode = true;
  edp->color_mode = GNOME_COLOR_MODE_DEFAULT;
  edp->supported_color_modes[0] = GNOME_COLOR_MODE_DEFAULT;
  edp->supported_color_modes[1] = GNOME_COLOR_MODE_SDR_NATIVE;
  edp->supported_color_mode_count = 2;
  edp->mode_count = 2;
  edp->current_mode_index = 1;

  strcpy(edp->modes[0].native_id, "2560x1600@165.019");
  assert(gnome_format_safe_mode_id(2560, 1600, 165.018768, false, edp->modes[0].safe_id, sizeof(edp->modes[0].safe_id)));
  edp->modes[0].width = 2560;
  edp->modes[0].height = 1600;
  edp->modes[0].refresh_rate = 165.018768;
  edp->modes[0].is_preferred = true;
  edp->modes[0].supported_scales[0] = 1.0;
  edp->modes[0].supported_scales[1] = 1.25;
  edp->modes[0].supported_scales[2] = 1.5;
  edp->modes[0].supported_scale_count = 3;

  strcpy(edp->modes[1].native_id, "2560x1600@165.019+vrr");
  assert(gnome_format_safe_mode_id(2560, 1600, 165.018768, true, edp->modes[1].safe_id, sizeof(edp->modes[1].safe_id)));
  edp->modes[1].width = 2560;
  edp->modes[1].height = 1600;
  edp->modes[1].refresh_rate = 165.018768;
  edp->modes[1].is_current = true;
  edp->modes[1].is_vrr = true;
  edp->modes[1].supported_scales[0] = 1.0;
  edp->modes[1].supported_scales[1] = 1.25;
  edp->modes[1].supported_scales[2] = 2.0;
  edp->modes[1].supported_scale_count = 3;

  // Monitor 1: virtual display Virtual-1 (HDR10 capable, initially disabled)
  struct gnome_monitor *virt = &state->monitors[1];
  strcpy(virt->connector, "Virtual-1");
  virt->enabled = false;
  virt->primary = false;
  virt->priority = 0;
  virt->scale = 1.0;
  virt->transform = 0u;
  virt->has_color_mode = true;
  virt->color_mode = GNOME_COLOR_MODE_DEFAULT;
  virt->supported_color_modes[0] = GNOME_COLOR_MODE_DEFAULT;
  virt->supported_color_modes[1] = GNOME_COLOR_MODE_BT2100;
  virt->supported_color_mode_count = 2;
  virt->mode_count = 2;
  virt->current_mode_index = -1;

  strcpy(virt->modes[0].native_id, "1920x1080@120.000");
  assert(gnome_format_safe_mode_id(1920, 1080, 120.0, false, virt->modes[0].safe_id, sizeof(virt->modes[0].safe_id)));
  virt->modes[0].width = 1920;
  virt->modes[0].height = 1080;
  virt->modes[0].refresh_rate = 120.0;
  virt->modes[0].is_preferred = true;
  virt->modes[0].supported_scales[0] = 1.0;
  virt->modes[0].supported_scales[1] = 1.25;
  virt->modes[0].supported_scales[2] = 1.5;
  virt->modes[0].supported_scale_count = 3;

  strcpy(virt->modes[1].native_id, "1920x1080@120.000+vrr");
  assert(gnome_format_safe_mode_id(1920, 1080, 120.0, true, virt->modes[1].safe_id, sizeof(virt->modes[1].safe_id)));
  virt->modes[1].width = 1920;
  virt->modes[1].height = 1080;
  virt->modes[1].refresh_rate = 120.0;
  virt->modes[1].is_vrr = true;
  virt->modes[1].supported_scales[0] = 1.0;
  virt->modes[1].supported_scales[1] = 1.25;
  virt->modes[1].supported_scales[2] = 1.5;
  virt->modes[1].supported_scale_count = 3;

  return state;
}

int main(void) {
  // 1. Safe mode ID & rotation mapping
  char mode_id[VIBEPOLLO_GNOME_ID_MAX];
  assert(gnome_format_safe_mode_id(2560, 1600, 165.018768, true, mode_id, sizeof(mode_id)));
  assert(!strcmp(mode_id, "2560x1600_165019_vrr"));
  assert(gnome_safe_identifier(mode_id));
  assert(!gnome_safe_identifier("2560x1600@165.019+vrr"));

  const char *rotations[] = {"none", "left", "inverted", "right", "flipped", "flipped90", "flipped180", "flipped270"};
  const int expected_masks[] = {1, 2, 4, 8, 16, 32, 64, 128};
  for (uint32_t t = 0; t < 8; ++t) {
    uint32_t parsed = 99u;
    assert(gnome_parse_rotation_to_transform(rotations[t], &parsed));
    assert(parsed == t);
    assert(gnome_transform_to_kscreen_rotation(t) == expected_masks[t]);
  }

  // 2. JSON serialization matches KScreen schema
  struct gnome_display_state *state = make_fixture_state();
  char *json_buf = NULL;
  size_t json_len = 0;
  FILE *mem = open_memstream(&json_buf, &json_len);
  assert(mem != NULL);
  assert(gnome_write_kscreen_json(mem, state));
  fclose(mem);
  assert(strstr(json_buf, "\"name\":\"eDP-1\"") != NULL);
  assert(strstr(json_buf, "\"currentModeId\":\"2560x1600_165019_vrr\"") != NULL);
  assert(strstr(json_buf, "\"supportedScales\":[1,1.25,1.5]") != NULL);
  assert(strstr(json_buf, "\"hdr\":false") != NULL);
  assert(strstr(json_buf, "\"name\":\"Virtual-1\"") != NULL);
  assert(strstr(json_buf, "\"maxSize\":{\"width\":65536,\"height\":65536}") != NULL);
  free(json_buf);

  // 3. Exclusive virtual display + VRR upgrade + scale snapping + HDR bt2100
  assert(gnome_apply_argument(state, "output.eDP-1.disable"));
  assert(gnome_apply_argument(state, "output.Virtual-1.enable"));
  assert(gnome_apply_argument(state, "output.Virtual-1.mode.1920x1080_120000"));
  assert(gnome_apply_argument(state, "output.Virtual-1.vrrpolicy.always"));
  assert(gnome_apply_argument(state, "output.Virtual-1.scale.1.22"));
  assert(gnome_apply_argument(state, "output.Virtual-1.position.0,0"));
  assert(gnome_apply_argument(state, "output.Virtual-1.priority.1"));
  assert(gnome_apply_argument(state, "output.Virtual-1.hdr.enable"));
  assert(gnome_apply_argument(state, "output.Virtual-1.rotation.left"));
  assert(gnome_apply_argument(state, "output.Virtual-1.addCustomMode.1920.1080.120.reduced"));
  assert(gnome_finalize_apply_state(state));

  assert(!state->monitors[0].enabled);
  assert(state->monitors[1].enabled && state->monitors[1].primary);
  assert(state->monitors[1].current_mode_index == 1);  // upgraded to +vrr
  assert(fabs(state->monitors[1].scale - 1.25) < 0.001);  // snapped from 1.22 -> 1.25
  assert(state->monitors[1].color_mode == GNOME_COLOR_MODE_BT2100);
  assert(state->monitors[1].transform == 1u);
  free(state);

  // 4. Reject explicit HDR on SDR-only physical panel
  state = make_fixture_state();
  assert(gnome_apply_argument(state, "output.eDP-1.hdr.enable"));
  assert(!gnome_finalize_apply_state(state));
  free(state);

  // 5. Reject disabling every output
  state = make_fixture_state();
  assert(gnome_apply_argument(state, "output.eDP-1.disable"));
  assert(!gnome_finalize_apply_state(state));
  free(state);

  // 6. Negative coordinate normalization for Mutter (>= 0)
  state = make_fixture_state();
  assert(gnome_apply_argument(state, "output.Virtual-1.enable"));
  assert(gnome_apply_argument(state, "output.Virtual-1.position.-1920,-100"));
  assert(gnome_apply_argument(state, "output.eDP-1.position.0,0"));
  assert(gnome_apply_argument(state, "output.eDP-1.priority.1"));
  assert(gnome_apply_argument(state, "output.Virtual-1.priority.2"));
  assert(gnome_finalize_apply_state(state));
  assert(state->monitors[1].x == 0 && state->monitors[1].y == 0);
  assert(state->monitors[0].x == 1920 && state->monitors[0].y == 100);
  assert(state->monitors[0].primary && !state->monitors[1].primary);
  free(state);

  // 7. Reject malformed / unknown arguments
  state = make_fixture_state();
  assert(!gnome_apply_argument(state, "output.UNKNOWN-1.enable"));
  assert(!gnome_apply_argument(state, "output.eDP-1.mode.nonexistent"));
  assert(!gnome_apply_argument(state, "output.eDP-1.rotation.diagonal"));
  assert(!gnome_apply_argument(state, "output.eDP-1.scale.99.0"));
  free(state);

  // 8. Overlapping outputs (e.g. restore enabling eDP-1 at 0,0 while Virtual-1 is at 0,0)
  // are packed edge-to-edge in logical coordinates so Mutter accepts the config.
  state = make_fixture_state();
  assert(gnome_apply_argument(state, "output.Virtual-1.enable"));
  assert(gnome_apply_argument(state, "output.Virtual-1.position.0,0"));
  assert(gnome_apply_argument(state, "output.eDP-1.position.0,0"));
  assert(gnome_apply_argument(state, "output.eDP-1.priority.1"));
  assert(gnome_apply_argument(state, "output.Virtual-1.priority.2"));
  assert(gnome_finalize_apply_state(state));
  assert(state->monitors[0].x == 0 && state->monitors[0].y == 0);
  assert(state->monitors[1].x == 2048 && state->monitors[1].y == 0);  // 2560 / 1.25 = 2048
  free(state);

  // 9. Fractional-scale gap (physical width 2560 instead of logical 2048) is closed.
  state = make_fixture_state();
  assert(gnome_apply_argument(state, "output.Virtual-1.enable"));
  assert(gnome_apply_argument(state, "output.eDP-1.position.0,0"));
  assert(gnome_apply_argument(state, "output.Virtual-1.position.2560,0"));
  assert(gnome_finalize_apply_state(state));
  assert(state->monitors[0].x == 0 && state->monitors[0].y == 0);
  assert(state->monitors[1].x == 2048 && state->monitors[1].y == 0);
  free(state);

  // 10. Single enabled output at non-zero origin is shifted to (0, 0).
  state = make_fixture_state();
  assert(gnome_apply_argument(state, "output.eDP-1.disable"));
  assert(gnome_apply_argument(state, "output.Virtual-1.enable"));
  assert(gnome_apply_argument(state, "output.Virtual-1.position.2048,500"));
  assert(gnome_finalize_apply_state(state));
  assert(state->monitors[1].x == 0 && state->monitors[1].y == 0);
  free(state);

  // 11. Left placement with centered vertical alignment is preserved across gap packing.
  state = make_fixture_state();
  assert(gnome_apply_argument(state, "output.Virtual-1.enable"));
  assert(gnome_apply_argument(state, "output.Virtual-1.position.0,100"));
  assert(gnome_apply_argument(state, "output.eDP-1.position.2560,0"));
  assert(gnome_apply_argument(state, "output.eDP-1.priority.1"));
  assert(gnome_apply_argument(state, "output.Virtual-1.priority.2"));
  assert(gnome_finalize_apply_state(state));
  assert(state->monitors[1].x == 0 && state->monitors[1].y == 100);
  assert(state->monitors[0].x == 1920 && state->monitors[0].y == 0);
  free(state);

  // 12. Above placement is packed vertically edge-to-edge instead of forced horizontal.
  state = make_fixture_state();
  assert(gnome_apply_argument(state, "output.Virtual-1.enable"));
  assert(gnome_apply_argument(state, "output.Virtual-1.position.0,0"));
  assert(gnome_apply_argument(state, "output.eDP-1.position.0,1400"));
  assert(gnome_finalize_apply_state(state));
  assert(state->monitors[1].x == 0 && state->monitors[1].y == 0);
  assert(state->monitors[0].x == 0 && state->monitors[0].y == 1080);
  free(state);

  puts("PASS: GNOME Mutter DisplayConfig JSON translation, VRR/HDR/scale/rotation delta apply, and validation");
  return 0;
}
