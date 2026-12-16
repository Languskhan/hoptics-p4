#!/bin/sh
# Apply the mechanical LVGL 9.1 -> 9.3 renames (see tools/lvgl93_migration.md) to the given files, in place.
# Safe to run more than once. Usage:
#   sh firmware/tools/lvgl93_migrate.sh firmware/main/*.cpp firmware/main/*.c firmware/main/*.h
# Only whole identifiers are replaced. lv_obj_move_foreground/background are rewritten only when the argument has
# no parentheses in it (the script prints any call it could not rewrite, so you can fix it by hand).
set -e
[ $# -gt 0 ] || { echo "usage: $0 file..." >&2; exit 2; }
for f in "$@"; do
    [ -f "$f" ] || continue
    sed -i \
        -e 's/\bLV_LABEL_LONG_WRAP\b/LV_LABEL_LONG_MODE_WRAP/g' \
        -e 's/\bLV_LABEL_LONG_DOT\b/LV_LABEL_LONG_MODE_DOTS/g' \
        -e 's/\bLV_LABEL_LONG_SCROLL_CIRCULAR\b/LV_LABEL_LONG_MODE_SCROLL_CIRCULAR/g' \
        -e 's/\bLV_LABEL_LONG_SCROLL\b/LV_LABEL_LONG_MODE_SCROLL/g' \
        -e 's/\bLV_LABEL_LONG_CLIP\b/LV_LABEL_LONG_MODE_CLIP/g' \
        -e 's/\blv_obj_clear_flag\b/lv_obj_remove_flag/g' \
        -e 's/\blv_obj_clear_state\b/lv_obj_remove_state/g' \
        -e 's/\blv_chart_set_all_value\b/lv_chart_set_all_values/g' \
        -e 's/\blv_chart_set_range\b/lv_chart_set_axis_range/g' \
        -e 's/\blv_chart_set_value_by_id\b/lv_chart_set_series_value_by_id/g' \
        -e 's/\blv_chart_get_x_array\b/lv_chart_get_series_x_array/g' \
        -e 's/\blv_chart_get_y_array\b/lv_chart_get_series_y_array/g' \
        -e 's/\blv_chart_set_ext_x_array\b/lv_chart_set_series_ext_x_array/g' \
        -e 's/\blv_chart_set_ext_y_array\b/lv_chart_set_series_ext_y_array/g' \
        -e 's/\blv_anim_set_time\b/lv_anim_set_duration/g' \
        -e 's/\blv_anim_set_playback_time\b/lv_anim_set_reverse_duration/g' \
        -e 's/\blv_anim_set_playback_duration\b/lv_anim_set_reverse_duration/g' \
        -e 's/\blv_anim_set_playback_delay\b/lv_anim_set_reverse_delay/g' \
        -e 's/\blv_obj_get_child_by_id\b/lv_obj_find_by_id/g' \
        -e 's/\blv_obj_update_flag\b/lv_obj_set_flag/g' \
        -e 's/\blv_spangroup_new_span\b/lv_spangroup_add_span/g' \
        -e 's/\blv_spangroup_refr_mode\b/lv_spangroup_refresh/g' \
        -e 's/\blv_slider_set_left_value\b/lv_slider_set_start_value/g' \
        -e 's/\blv_obj_move_foreground(\([^()]*\))/lv_obj_move_to_index(\1, -1)/g' \
        -e 's/\blv_obj_move_background(\([^()]*\))/lv_obj_move_to_index(\1, 0)/g' \
        "$f"
    grep -nE '\blv_obj_move_(fore|back)ground\b' "$f" | sed "s|^|$f: rewrite by hand: |" >&2 || true
done
