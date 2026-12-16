# LVGL 9.1.0 -> 9.3.0 migration (esp_lvgl_port 2.6.0 -> 2.9.3)

## Versions

| Component | Old | New | Source used for deps/ |
|---|---|---|---|
| lvgl/lvgl | 9.1.0 | **9.3.0** | github.com/lvgl/lvgl tag `v9.3.0`, commit `c033a98afddd65aaafeebea625382a94020fe4a7` |
| espressif/esp_lvgl_port | 2.6.0 | **2.9.3** | github.com/espressif/esp-bsp `components/esp_lvgl_port` at commit `1ba80e2b62fc5794c1ecc190e53c8947ec45592d` (version 2.9.3 in its idf_component.yml) |

Licences are unchanged: LVGL MIT (only the copyright year moved to 2025), esp_lvgl_port Apache-2.0 (file identical).
The component registry could not be reached from the build machine, so deps/ was filled from the git tags above
(`git archive`). The registry packages are built from the same sources. A network build with the component manager
on will fetch the pinned registry versions from `main/idf_component.yml`.

To refresh a local deps/ folder: replace `deps/lvgl__lvgl` and `deps/espressif__esp_lvgl_port` with those trees,
then **delete `sdkconfig`** (or run `idf.py reconfigure`) so the new LVGL Kconfig options get their defaults.

## Why 9.3 and not 9.4: PPA

- LVGL 9.3 has no PPA draw unit (it arrived in 9.4).
- LVGL 9.4.0's PPA unit (`src/draw/espressif/ppa`) is not usable with partial rendering. The fill writes at offset 0
  of the draw buffer, with the fill width used as the picture width (wrong place, wrong stride). The image blend ignores
  the target position. It also marks a task finished while the non-blocking PPA job is still writing. And its
  cache-sync helper has broken align-down maths and leaves `draw_area` uninitialised. The `release/v9.4` branch still
  has the same fill code. LVGL 9.5 rewrote it (relative coordinates, blocking jobs, per-row C2M/M2C cache sync).
- esp_lvgl_port's `CONFIG_LVGL_PORT_ENABLE_PPA` only rotates the screen. This panel is not rotated, so the option
  would only cost a screen-sized buffer.
- So PPA stays off. To try it later: LVGL >= 9.5, `CONFIG_LV_USE_PPA=y`, `CONFIG_LV_DRAW_BUF_ALIGN=64` and
  `CONFIG_LV_ATTRIBUTE_MEM_ALIGN_SIZE=64` (cache line). It only takes opaque, square-cornered, gradient-free fills
  (and plain unscaled RGB565 images with `LV_USE_PPA_IMG`). Most of this UI is rounded cards and text, so expect a
  small gain. Check it on the panel before shipping.

## Renames applied (old -> new). `tools/lvgl93_migrate.sh` applies all of these.

These old names still compile in 9.3 (they are `#define`s in `lv_api_map_v8.h` / `lv_api_map_v9_1.h`), so the
compiler does not flag them. They are deprecated and will go away.

| Old | New | Where it was used |
|---|---|---|
| `LV_LABEL_LONG_WRAP` | `LV_LABEL_LONG_MODE_WRAP` | ui, ui_chat, ui_fleet, ui_home, ui_reach, ui_settings |
| `LV_LABEL_LONG_DOT` | `LV_LABEL_LONG_MODE_DOTS` | ui, ui_alerts, ui_chat, ui_chrome, ui_fleet, ui_home, ui_radio, ui_reach, ui_settings |
| `LV_LABEL_LONG_CLIP` | `LV_LABEL_LONG_MODE_CLIP` | ui_home, ui_radio |
| `LV_LABEL_LONG_SCROLL` / `_SCROLL_CIRCULAR` | `LV_LABEL_LONG_MODE_SCROLL` / `_SCROLL_CIRCULAR` | (none yet) |
| `lv_obj_clear_flag` | `lv_obj_remove_flag` | map, theme, ui, ui_alerts, ui_chat, ui_chrome, ui_fleet, ui_home, ui_radio, ui_reach, ui_settings |
| `lv_obj_clear_state` | `lv_obj_remove_state` | ui_settings |
| `lv_obj_move_foreground(o)` | `lv_obj_move_to_index(o, -1)` | ui, ui_home, ui_settings |
| `lv_obj_move_background(o)` | `lv_obj_move_to_index(o, 0)` | theme |
| `lv_chart_set_all_value` | `lv_chart_set_all_values` | ui_home |
| `lv_chart_set_range` | `lv_chart_set_axis_range` | ui_home |
| `lv_chart_get_y_array` | `lv_chart_get_series_y_array` | ui_home |
| `lv_chart_get_x_array`, `lv_chart_set_value_by_id`, `lv_chart_set_ext_x/y_array` | `lv_chart_get_series_x_array`, `lv_chart_set_series_value_by_id`, `lv_chart_set_series_ext_x/y_array` | (none yet) |
| `lv_anim_set_time`, `lv_anim_set_playback_time/_duration`, `lv_anim_set_playback_delay` | `lv_anim_set_duration`, `lv_anim_set_reverse_duration`, `lv_anim_set_reverse_delay` | (none yet) |
| `lv_obj_get_child_by_id`, `lv_obj_update_flag` | `lv_obj_find_by_id`, `lv_obj_set_flag` | (none yet) |
| `lv_spangroup_new_span`, `lv_spangroup_refr_mode`, `lv_slider_set_left_value` | `lv_spangroup_add_span`, `lv_spangroup_refresh`, `lv_slider_set_start_value` | (none yet) |

## Breaking changes fixed by hand (the script cannot do these)

| What | Old (9.1) | New (9.3) | Where |
|---|---|---|---|
| Triangle draw descriptor fields | `d.bg_color`, `d.bg_opa`, `d.bg_grad` | `d.color`, `d.opa`, `d.grad` | ui.cpp `hud_diamond_draw` |
| `lv_draw_triangle_dsc_init` no longer sets opacity | opa = COVER | opa = 0: **set `d.opa` yourself** or nothing draws | ui.cpp |
| `lv_theme_t` is opaque (copying a theme needs the struct) | `#include "lvgl.h"` was enough | also `#include "src/themes/lv_theme_private.h"` (what LVGL's own example does) | theme.cpp |

Other things to watch for in new code (none in main/ today):
- `lv_draw_*_dsc_t` gained `base.layer`; descriptors set up by `lv_obj_init_draw_*_dsc()` fill it in.
- `lv_image_dsc_t` and the font descriptors are unchanged. Fonts from lv_font_conv 1.5.x for 9.1 (`hx_*.c`) build and render identically.
- The perf monitor label is now made when the display is created (before, a timer made it shortly after).
  `lv_sysmon_show_performance()` and `lv_sysmon_hide_performance()` are public in 9.3. ui_settings.cpp still finds the
  label on the system layer, and that still works.
- Label recolour (`"#ff0000 red#"`) is back, but only when `lv_label_set_recolor(label, true)` is called. It is off by
  default, so mesh text containing `#` is drawn as-is.

## Behaviour and look: what changed, what was kept

Checked by rendering the same scene with 9.1.0 and 9.3.0 on the host (RGB565, 1024x600, partial render) and comparing
pixels. The scene had all seven HUD fonts, the Montserrat + extra-glyph + emoji (imgfont, RGB565A8) fallback chain,
DOTS/WRAP/CLIP labels, a pressed and a default button, a sparkline chart, the radar scale, arcs, lines, a switch, a
slider, a canvas, an RGB565 image and a scrolled card. Everything was pixel-identical except:

- **Line-break characters**: 9.3's Kconfig default dropped `]`. `sdkconfig.defaults` pins 9.1's `" ,.;:-_)]}"`.
- **Multi-line DOTS label cut at a word end**: 9.3 keeps the space before the dots (`line ...` vs `line...`).
  One-line DOTS labels (all the HUD/name fields) are identical.
- **Full image recolour** (Night-red logo): 9.3 hits the exact theme colour; 9.1 came out about one RGB565 step darker.
- **Slider knob**: anti-aliased edge moved about half a pixel.
- **Pressed buttons**: the default theme now darkens with `recolor` (black, 35/255) instead of a colour filter. Both
  also darken the button label, and the rendered result is pixel-identical. Disabled state works the same way
  (grey recolour at 50%).
- Message box header/footer can no longer scroll, and the content stretches only when the box has a fixed height.
  `confirm()` uses content height, so it looks the same.

## Size (idf.py size, same source and sdkconfig.defaults, ESP-IDF 5.5.6)

| | 9.1.0 / port 2.6.0 | 9.3.0 / port 2.9.3 | Change |
|---|---|---|---|
| App image | 4,011,080 B | 4,088,698 B | +77.6 KB (+1.9 %); 22 % of the 5 MB app partition still free |
| Flash .text | 1,321,100 B | 1,390,866 B | +69.8 KB |
| Flash .rodata | 2,576,064 B | 2,583,984 B | +7.9 KB |
| Internal RAM (DIRAM .data + .bss) | 44,916 B | 44,932 B | +16 B |
| liblvgl (flash) | 394,874 B | 469,113 B | +74 KB |

Draw buffers are unchanged: two 1024x100 RGB565 partial buffers (2 x 200 KB) in PSRAM, flushed by the DPI panel's 2D-DMA.
