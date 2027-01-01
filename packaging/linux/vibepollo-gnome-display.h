#ifndef VIBEPOLLO_GNOME_DISPLAY_H
#define VIBEPOLLO_GNOME_DISPLAY_H

// Pure translation and state-mutation helpers for GNOME/Mutter DisplayConfig.
// Executed only inside the unprivileged, capability-free session helper after
// the broker permanently drops to the bound desktop UID.

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VIBEPOLLO_GNOME_MAX_MONITORS 64
#define VIBEPOLLO_GNOME_MAX_MODES 256
#define VIBEPOLLO_GNOME_MAX_SCALES 32
#define VIBEPOLLO_GNOME_MAX_COLOR_MODES 8
#define VIBEPOLLO_GNOME_ID_MAX 128

enum gnome_color_mode {
  GNOME_COLOR_MODE_DEFAULT = 0u,
  GNOME_COLOR_MODE_BT2100 = 1u,
  GNOME_COLOR_MODE_SDR_NATIVE = 2u,
};

struct gnome_mode {
  char native_id[VIBEPOLLO_GNOME_ID_MAX];
  char safe_id[VIBEPOLLO_GNOME_ID_MAX];
  int width;
  int height;
  double refresh_rate;
  double preferred_scale;
  double supported_scales[VIBEPOLLO_GNOME_MAX_SCALES];
  size_t supported_scale_count;
  bool is_current;
  bool is_preferred;
  bool is_vrr;
};

struct gnome_monitor {
  char connector[VIBEPOLLO_GNOME_ID_MAX];
  struct gnome_mode modes[VIBEPOLLO_GNOME_MAX_MODES];
  size_t mode_count;
  bool enabled;
  bool primary;
  int x;
  int y;
  double scale;
  uint32_t transform;  // Mutter transform 0..7
  int priority;        // KScreen-compatible priority (1 = primary, 2..N = enabled, 0 = disabled)
  bool underscanning;
  bool has_color_mode;
  uint32_t color_mode;
  uint32_t supported_color_modes[VIBEPOLLO_GNOME_MAX_COLOR_MODES];
  size_t supported_color_mode_count;
  int current_mode_index;  // -1 if none

  // Pending apply-delta tracking
  bool prefer_vrr;
  bool priority_explicit;
  bool color_mode_explicit;
  bool scale_explicit;
  bool pos_explicit;
};

struct gnome_display_state {
  uint32_t serial;
  uint32_t layout_mode;
  bool has_layout_mode;
  struct gnome_monitor monitors[VIBEPOLLO_GNOME_MAX_MONITORS];
  size_t monitor_count;
};

static bool gnome_safe_identifier(const char *value) {
  if (!value || !*value) return false;
  size_t length = 0;
  for (const unsigned char *cursor = (const unsigned char *) value; *cursor; ++cursor, ++length) {
    if (length >= VIBEPOLLO_GNOME_ID_MAX - 1) return false;
    if (!isalnum(*cursor) && *cursor != '_' && *cursor != '-') return false;
  }
  return length > 0;
}

static bool gnome_format_safe_mode_id(
  int width,
  int height,
  double refresh_rate,
  bool is_vrr,
  char *out,
  size_t out_size
) {
  if (!out || out_size < 16 || width <= 0 || height <= 0 || !isfinite(refresh_rate) || refresh_rate < 0.0) {
    return false;
  }
  const long long millihz = llround(refresh_rate * 1000.0);
  if (millihz < 0 || millihz > 10000000LL) return false;
  const int written = snprintf(
    out, out_size, "%dx%d_%lld%s",
    width, height, millihz, is_vrr ? "_vrr" : ""
  );
  return written > 0 && (size_t) written < out_size;
}

static int gnome_transform_to_kscreen_rotation(uint32_t transform) {
  switch (transform) {
    case 0u: return 1;    // normal / none
    case 1u: return 2;    // 90 / left
    case 2u: return 4;    // 180 / inverted
    case 3u: return 8;    // 270 / right
    case 4u: return 16;   // flipped
    case 5u: return 32;   // flipped-90
    case 6u: return 64;   // flipped-180
    case 7u: return 128;  // flipped-270
    default: return 1;
  }
}

static bool gnome_parse_rotation_to_transform(const char *rotation, uint32_t *transform) {
  if (!rotation || !transform) return false;
  if (!strcmp(rotation, "none")) { *transform = 0u; return true; }
  if (!strcmp(rotation, "left")) { *transform = 1u; return true; }
  if (!strcmp(rotation, "inverted")) { *transform = 2u; return true; }
  if (!strcmp(rotation, "right")) { *transform = 3u; return true; }
  if (!strcmp(rotation, "flipped")) { *transform = 4u; return true; }
  if (!strcmp(rotation, "flipped90")) { *transform = 5u; return true; }
  if (!strcmp(rotation, "flipped180")) { *transform = 6u; return true; }
  if (!strcmp(rotation, "flipped270")) { *transform = 7u; return true; }
  return false;
}

static bool gnome_monitor_supports_color_mode(const struct gnome_monitor *monitor, uint32_t color_mode) {
  for (size_t i = 0; i < monitor->supported_color_mode_count; ++i) {
    if (monitor->supported_color_modes[i] == color_mode) return true;
  }
  return false;
}

static double gnome_snap_scale_for_mode(const struct gnome_mode *mode, double requested_scale) {
  if (!isfinite(requested_scale) || requested_scale < 0.25 || requested_scale > 5.0) {
    requested_scale = 1.0;
  }
  if (!mode || mode->supported_scale_count == 0) {
    return requested_scale;
  }
  double best = mode->supported_scales[0];
  double best_diff = fabs(best - requested_scale);
  for (size_t i = 1; i < mode->supported_scale_count; ++i) {
    const double candidate = mode->supported_scales[i];
    const double diff = fabs(candidate - requested_scale);
    if (diff < best_diff) {
      best = candidate;
      best_diff = diff;
    }
  }
  return best;
}

static struct gnome_monitor *gnome_find_monitor(struct gnome_display_state *state, const char *connector) {
  for (size_t i = 0; i < state->monitor_count; ++i) {
    if (!strcmp(state->monitors[i].connector, connector)) {
      return &state->monitors[i];
    }
  }
  return NULL;
}

static int gnome_find_mode_index(const struct gnome_monitor *monitor, const char *mode_token) {
  if (!monitor || !mode_token || !*mode_token) return -1;
  // 1. Exact safe_id or native_id match.
  for (size_t i = 0; i < monitor->mode_count; ++i) {
    if (!strcmp(monitor->modes[i].safe_id, mode_token) ||
        !strcmp(monitor->modes[i].native_id, mode_token)) {
      return (int) i;
    }
  }
  // 2. Fallback: numeric 1-based index if a caller sent an integer mode token.
  char *end = NULL;
  errno = 0;
  const unsigned long index = strtoul(mode_token, &end, 10);
  if (!errno && end && *end == '\0' && index >= 1 && index <= monitor->mode_count) {
    return (int) (index - 1);
  }
  return -1;
}

static int gnome_pick_default_mode_index(const struct gnome_monitor *monitor) {
  if (!monitor || monitor->mode_count == 0) return -1;
  if (monitor->current_mode_index >= 0 && (size_t) monitor->current_mode_index < monitor->mode_count) {
    return monitor->current_mode_index;
  }
  for (size_t i = 0; i < monitor->mode_count; ++i) {
    if (monitor->modes[i].is_current) return (int) i;
  }
  for (size_t i = 0; i < monitor->mode_count; ++i) {
    if (monitor->modes[i].is_preferred) return (int) i;
  }
  return 0;
}

static int gnome_upgrade_mode_to_vrr(const struct gnome_monitor *monitor, int mode_index) {
  if (!monitor || mode_index < 0 || (size_t) mode_index >= monitor->mode_count) return mode_index;
  const struct gnome_mode *selected = &monitor->modes[mode_index];
  if (selected->is_vrr) return mode_index;
  for (size_t i = 0; i < monitor->mode_count; ++i) {
    const struct gnome_mode *candidate = &monitor->modes[i];
    if (candidate->is_vrr &&
        candidate->width == selected->width &&
        candidate->height == selected->height &&
        fabs(candidate->refresh_rate - selected->refresh_rate) < 0.05) {
      return (int) i;
    }
  }
  return mode_index;
}

static void gnome_json_write_escaped(FILE *out, const char *value) {
  fputc('"', out);
  for (const unsigned char *cursor = (const unsigned char *) value; cursor && *cursor; ++cursor) {
    if (*cursor == '"' || *cursor == '\\') {
      fputc('\\', out);
      fputc((int) *cursor, out);
    } else if (*cursor >= 0x20 && *cursor <= 0x7e) {
      fputc((int) *cursor, out);
    }
  }
  fputc('"', out);
}

static bool gnome_write_kscreen_json(FILE *out, const struct gnome_display_state *state) {
  if (!out || !state) return false;
  if (fputs("{\"outputs\":[", out) == EOF) return false;
  for (size_t i = 0; i < state->monitor_count; ++i) {
    const struct gnome_monitor *m = &state->monitors[i];
    if (!gnome_safe_identifier(m->connector)) continue;
    if (i > 0 && fputc(',', out) == EOF) return false;
    const struct gnome_mode *cur =
      (m->current_mode_index >= 0 && (size_t) m->current_mode_index < m->mode_count)
        ? &m->modes[m->current_mode_index]
        : NULL;
    const int size_w = cur ? cur->width : 0;
    const int size_h = cur ? cur->height : 0;
    const double scale = (isfinite(m->scale) && m->scale >= 0.25 && m->scale <= 5.0) ? m->scale : 1.0;
    const bool hdr_active = m->has_color_mode && m->color_mode == GNOME_COLOR_MODE_BT2100;
    const int rotation = gnome_transform_to_kscreen_rotation(m->transform);

    fputs("{\"name\":", out);
    gnome_json_write_escaped(out, m->connector);
    fprintf(
      out,
      ",\"connected\":true,\"enabled\":%s,\"hdr\":%s,\"scale\":%.6g,"
      "\"rotation\":%d,\"priority\":%d,\"pos\":{\"x\":%d,\"y\":%d},"
      "\"size\":{\"width\":%d,\"height\":%d},\"currentModeId\":",
      m->enabled ? "true" : "false",
      hdr_active ? "true" : "false",
      scale,
      rotation,
      m->priority,
      m->x,
      m->y,
      size_w,
      size_h
    );
    gnome_json_write_escaped(out, cur ? cur->safe_id : "");

    fputs(",\"preferredModes\":[", out);
    bool first_pref = true;
    for (size_t j = 0; j < m->mode_count; ++j) {
      if (!m->modes[j].is_preferred) continue;
      if (!first_pref) fputc(',', out);
      first_pref = false;
      gnome_json_write_escaped(out, m->modes[j].safe_id);
    }

    fputs("],\"modes\":[", out);
    for (size_t j = 0; j < m->mode_count; ++j) {
      const struct gnome_mode *mode = &m->modes[j];
      if (j > 0) fputc(',', out);
      fputs("{\"id\":", out);
      gnome_json_write_escaped(out, mode->safe_id);
      fprintf(
        out,
        ",\"refreshRate\":%.6f,\"size\":{\"width\":%d,\"height\":%d}",
        mode->refresh_rate,
        mode->width,
        mode->height
      );
      if (mode->supported_scale_count > 0) {
        fputs(",\"supportedScales\":[", out);
        for (size_t s = 0; s < mode->supported_scale_count; ++s) {
          if (s > 0) fputc(',', out);
          fprintf(out, "%.6g", mode->supported_scales[s]);
        }
        fputc(']', out);
      }
      fputc('}', out);
    }
    fputs("]}", out);
  }
  fputs("],\"screen\":{\"maxSize\":{\"width\":65536,\"height\":65536}}}\n", out);
  return !ferror(out);
}

static bool gnome_apply_argument(struct gnome_display_state *state, const char *argument) {
  if (!state || !argument || strncmp(argument, "output.", 7) != 0) return false;
  const char *name_start = argument + 7;
  const char *dot = strchr(name_start, '.');
  if (!dot || dot == name_start || (size_t) (dot - name_start) >= VIBEPOLLO_GNOME_ID_MAX) return false;

  char connector[VIBEPOLLO_GNOME_ID_MAX] = {0};
  memcpy(connector, name_start, (size_t) (dot - name_start));
  if (!gnome_safe_identifier(connector)) return false;

  struct gnome_monitor *monitor = gnome_find_monitor(state, connector);
  if (!monitor) return false;

  const char *action = dot + 1;
  if (!strcmp(action, "enable")) {
    monitor->enabled = true;
    if (monitor->current_mode_index < 0) {
      monitor->current_mode_index = gnome_pick_default_mode_index(monitor);
    }
    if (monitor->scale < 0.25 || monitor->scale > 5.0) monitor->scale = 1.0;
    return true;
  }
  if (!strcmp(action, "disable")) {
    monitor->enabled = false;
    monitor->primary = false;
    monitor->priority = 0;
    return true;
  }
  if (!strcmp(action, "vrrpolicy.always")) {
    monitor->prefer_vrr = true;
    return true;
  }
  if (!strcmp(action, "hdr.enable")) {
    monitor->has_color_mode = true;
    monitor->color_mode = GNOME_COLOR_MODE_BT2100;
    monitor->color_mode_explicit = true;
    return true;
  }
  if (!strcmp(action, "hdr.disable")) {
    monitor->has_color_mode = true;
    monitor->color_mode = GNOME_COLOR_MODE_DEFAULT;
    monitor->color_mode_explicit = true;
    return true;
  }
  if (!strncmp(action, "rotation.", 9)) {
    uint32_t transform = 0u;
    if (!gnome_parse_rotation_to_transform(action + 9, &transform)) return false;
    monitor->transform = transform;
    return true;
  }
  if (!strncmp(action, "mode.", 5)) {
    const int idx = gnome_find_mode_index(monitor, action + 5);
    if (idx < 0) return false;
    monitor->current_mode_index = idx;
    return true;
  }
  if (!strncmp(action, "scale.", 6)) {
    char *end = NULL;
    errno = 0;
    const double parsed = strtod(action + 6, &end);
    if (errno || !end || *end != '\0' || !isfinite(parsed) || parsed < 0.25 || parsed > 5.0) return false;
    monitor->scale = parsed;
    monitor->scale_explicit = true;
    return true;
  }
  if (!strncmp(action, "position.", 9)) {
    const char *comma = strchr(action + 9, ',');
    if (!comma || comma == action + 9 || !comma[1]) return false;
    char x_buf[32] = {0};
    const size_t x_len = (size_t) (comma - (action + 9));
    if (x_len >= sizeof(x_buf)) return false;
    memcpy(x_buf, action + 9, x_len);
    char *end_x = NULL, *end_y = NULL;
    errno = 0;
    const long x = strtol(x_buf, &end_x, 10);
    const long y = strtol(comma + 1, &end_y, 10);
    if (errno || !end_x || *end_x != '\0' || !end_y || *end_y != '\0' ||
        x < -1000000L || x > 1000000L || y < -1000000L || y > 1000000L) return false;
    monitor->x = (int) x;
    monitor->y = (int) y;
    monitor->pos_explicit = true;
    return true;
  }
  if (!strncmp(action, "priority.", 9)) {
    char *end = NULL;
    errno = 0;
    const unsigned long prio = strtoul(action + 9, &end, 10);
    if (errno || !end || *end != '\0' || prio > 64UL) return false;
    monitor->priority = (int) prio;
    monitor->priority_explicit = true;
    return true;
  }
  if (!strncmp(action, "addCustomMode.", 14)) {
    // Custom modes for vibeshine_drm are registered at the kernel level via
    // vkms-control.sock and appear directly in Mutter's GetCurrentState.
    return true;
  }
  return false;
}

static void gnome_monitor_logical_size(const struct gnome_display_state *state,
                                       const struct gnome_monitor *m,
                                       int *out_w, int *out_h) {
  int w = 0;
  int h = 0;
  if (m && m->current_mode_index >= 0 && (size_t) m->current_mode_index < m->mode_count) {
    const struct gnome_mode *mode = &m->modes[m->current_mode_index];
    w = mode->width;
    h = mode->height;
    // Mutter transforms 1, 3, 5, 7 swap width and height (90° / 270°).
    if (m->transform == 1u || m->transform == 3u || m->transform == 5u || m->transform == 7u) {
      const int tmp = w;
      w = h;
      h = tmp;
    }
    const bool physical_layout = state && state->has_layout_mode && state->layout_mode == 2u;
    const double eff_scale = (!physical_layout && m->scale > 0.0) ? m->scale : 1.0;
    w = (int) lround((double) w / eff_scale);
    h = (int) lround((double) h / eff_scale);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
  }
  if (out_w) *out_w = w;
  if (out_h) *out_h = h;
}

static bool gnome_rects_overlap(int x1, int y1, int w1, int h1,
                                int x2, int y2, int w2, int h2) {
  return x1 < x2 + w2 && x2 < x1 + w1 && y1 < y2 + h2 && y2 < y1 + h1;
}

static bool gnome_rects_adjacent(int x1, int y1, int w1, int h1,
                                 int x2, int y2, int w2, int h2) {
  if (gnome_rects_overlap(x1, y1, w1, h1, x2, y2, w2, h2)) return false;
  const bool touch_x = (x1 + w1 == x2 || x2 + w2 == x1) && (y1 < y2 + h2 && y2 < y1 + h1);
  const bool touch_y = (y1 + h1 == y2 || y2 + h2 == y1) && (x1 < x2 + w2 && x2 < x1 + w1);
  return touch_x || touch_y;
}

static bool gnome_layout_is_mutter_valid(const struct gnome_display_state *state,
                                         const size_t *indices,
                                         const int *widths,
                                         const int *heights,
                                         size_t count) {
  if (count <= 1) return true;
  for (size_t a = 0; a < count; ++a) {
    const struct gnome_monitor *ma = &state->monitors[indices[a]];
    for (size_t b = a + 1; b < count; ++b) {
      const struct gnome_monitor *mb = &state->monitors[indices[b]];
      if (gnome_rects_overlap(ma->x, ma->y, widths[a], heights[a],
                              mb->x, mb->y, widths[b], heights[b])) {
        return false;
      }
    }
  }
  // Verify all enabled logical monitors form one edge-adjacent connected graph.
  bool visited[VIBEPOLLO_GNOME_MAX_MONITORS] = {false};
  size_t queue[VIBEPOLLO_GNOME_MAX_MONITORS] = {0};
  size_t head = 0, tail = 0;
  visited[0] = true;
  queue[tail++] = 0;
  while (head < tail) {
    const size_t cur = queue[head++];
    const struct gnome_monitor *mc = &state->monitors[indices[cur]];
    for (size_t next = 0; next < count; ++next) {
      if (visited[next]) continue;
      const struct gnome_monitor *mn = &state->monitors[indices[next]];
      if (gnome_rects_adjacent(mc->x, mc->y, widths[cur], heights[cur],
                               mn->x, mn->y, widths[next], heights[next])) {
        visited[next] = true;
        queue[tail++] = next;
      }
    }
  }
  return tail == count;
}

static bool gnome_finalize_apply_state(struct gnome_display_state *state) {
  if (!state) return false;
  size_t enabled_indices[VIBEPOLLO_GNOME_MAX_MONITORS] = {0};
  int logical_w[VIBEPOLLO_GNOME_MAX_MONITORS] = {0};
  int logical_h[VIBEPOLLO_GNOME_MAX_MONITORS] = {0};
  size_t enabled_count = 0;
  int best_primary_index = -1;
  int best_priority = INT_MAX;
  int min_x = INT_MAX;
  int min_y = INT_MAX;

  for (size_t i = 0; i < state->monitor_count; ++i) {
    struct gnome_monitor *m = &state->monitors[i];
    if (!m->enabled) {
      m->primary = false;
      m->priority = 0;
      continue;
    }
    if (m->current_mode_index < 0) {
      m->current_mode_index = gnome_pick_default_mode_index(m);
    }
    if (m->current_mode_index < 0) return false;
    if (m->prefer_vrr) {
      m->current_mode_index = gnome_upgrade_mode_to_vrr(m, m->current_mode_index);
    }
    const struct gnome_mode *mode = &m->modes[m->current_mode_index];
    m->scale = gnome_snap_scale_for_mode(mode, m->scale);

    // Mutter rejects ApplyMonitorsConfig if a requested color-mode is not
    // listed in supported-color-modes.
    if (m->has_color_mode && m->supported_color_mode_count > 0 &&
        !gnome_monitor_supports_color_mode(m, m->color_mode)) {
      if (m->color_mode_explicit && m->color_mode == GNOME_COLOR_MODE_BT2100) {
        return false;
      }
      m->has_color_mode = false;
    }

    if (m->priority > 0 && m->priority < best_priority) {
      best_priority = m->priority;
      best_primary_index = (int) i;
    }
    if (m->x < min_x) min_x = m->x;
    if (m->y < min_y) min_y = m->y;

    enabled_indices[enabled_count] = i;
    gnome_monitor_logical_size(state, m, &logical_w[enabled_count], &logical_h[enabled_count]);
    ++enabled_count;
  }

  if (enabled_count == 0) return false;

  if (best_primary_index < 0) {
    for (size_t i = 0; i < state->monitor_count; ++i) {
      if (state->monitors[i].enabled && state->monitors[i].primary) {
        best_primary_index = (int) i;
        break;
      }
    }
  }
  if (best_primary_index < 0) {
    best_primary_index = (int) enabled_indices[0];
  }

  for (size_t k = 0; k < enabled_count; ++k) {
    struct gnome_monitor *m = &state->monitors[enabled_indices[k]];
    m->primary = ((int) enabled_indices[k] == best_primary_index);
    // Mutter requires the enabled bounding box to start at (0, 0).
    m->x -= min_x;
    m->y -= min_y;
  }

  // Mutter strictly rejects overlapping or non-adjacent logical monitors
  // (e.g. when KScreen callers compute positions in physical pixels under
  // fractional scaling or temporarily enable a restored output at (0, 0)
  // before disabling the virtual display). Pack edge-to-edge while preserving
  // the requested horizontal (left/right) or vertical (above/below) ordering
  // and perpendicular alignment when invalid.
  if (!gnome_layout_is_mutter_valid(state, enabled_indices, logical_w, logical_h, enabled_count)) {
    int req_min_x = INT_MAX, req_max_x = INT_MIN;
    int req_min_y = INT_MAX, req_max_y = INT_MIN;
    for (size_t k = 0; k < enabled_count; ++k) {
      const struct gnome_monitor *m = &state->monitors[enabled_indices[k]];
      if (m->x < req_min_x) req_min_x = m->x;
      if (m->x > req_max_x) req_max_x = m->x;
      if (m->y < req_min_y) req_min_y = m->y;
      if (m->y > req_max_y) req_max_y = m->y;
    }
    const bool pack_vertical = (req_max_y - req_min_y) > (req_max_x - req_min_x);

    size_t order[VIBEPOLLO_GNOME_MAX_MONITORS] = {0};
    for (size_t k = 0; k < enabled_count; ++k) order[k] = k;
    for (size_t a = 0; a < enabled_count; ++a) {
      for (size_t b = a + 1; b < enabled_count; ++b) {
        const struct gnome_monitor *ma = &state->monitors[enabled_indices[order[a]]];
        const struct gnome_monitor *mb = &state->monitors[enabled_indices[order[b]]];
        bool swap = false;
        if (pack_vertical) {
          if (mb->y != ma->y) swap = mb->y < ma->y;
          else if (mb->x != ma->x) swap = mb->x < ma->x;
          else if (mb->primary != ma->primary) swap = mb->primary;
          else swap = enabled_indices[order[b]] < enabled_indices[order[a]];
        } else {
          if (mb->x != ma->x) swap = mb->x < ma->x;
          else if (mb->y != ma->y) swap = mb->y < ma->y;
          else if (mb->primary != ma->primary) swap = mb->primary;
          else swap = enabled_indices[order[b]] < enabled_indices[order[a]];
        }
        if (swap) {
          const size_t tmp = order[a];
          order[a] = order[b];
          order[b] = tmp;
        }
      }
    }

    if (pack_vertical) {
      int cursor_y = 0;
      int packed_min_x = INT_MAX;
      for (size_t k = 0; k < enabled_count; ++k) {
        const size_t slot = order[k];
        struct gnome_monitor *m = &state->monitors[enabled_indices[slot]];
        m->y = cursor_y;
        if (k > 0) {
          const size_t prev_slot = order[k - 1];
          const struct gnome_monitor *prev = &state->monitors[enabled_indices[prev_slot]];
          const int min_touch_x = prev->x - logical_w[slot] + 1;
          const int max_touch_x = prev->x + logical_w[prev_slot] - 1;
          if (m->x < min_touch_x) m->x = min_touch_x;
          if (m->x > max_touch_x) m->x = max_touch_x;
        }
        if (m->x < packed_min_x) packed_min_x = m->x;
        cursor_y += logical_h[slot];
      }
      for (size_t k = 0; k < enabled_count; ++k) {
        state->monitors[enabled_indices[k]].x -= packed_min_x;
      }
    } else {
      int cursor_x = 0;
      int packed_min_y = INT_MAX;
      for (size_t k = 0; k < enabled_count; ++k) {
        const size_t slot = order[k];
        struct gnome_monitor *m = &state->monitors[enabled_indices[slot]];
        m->x = cursor_x;
        if (k > 0) {
          const size_t prev_slot = order[k - 1];
          const struct gnome_monitor *prev = &state->monitors[enabled_indices[prev_slot]];
          const int min_touch_y = prev->y - logical_h[slot] + 1;
          const int max_touch_y = prev->y + logical_h[prev_slot] - 1;
          if (m->y < min_touch_y) m->y = min_touch_y;
          if (m->y > max_touch_y) m->y = max_touch_y;
        }
        if (m->y < packed_min_y) packed_min_y = m->y;
        cursor_x += logical_w[slot];
      }
      for (size_t k = 0; k < enabled_count; ++k) {
        state->monitors[enabled_indices[k]].y -= packed_min_y;
      }
    }
  }

  return true;
}

#endif
