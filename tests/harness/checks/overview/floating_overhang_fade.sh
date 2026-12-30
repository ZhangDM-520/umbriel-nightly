#!/usr/bin/env bash
# An inactive workspace's floating card overhanging along the workspace axis stays visible in settled overview,
# fades in smoothly as overview opens, and fades out smoothly as overview closes instead of snapping on teardown.
set -euo pipefail
source "$UMBRIEL_HARNESS_LIB"

readonly CLIENT="${UMBRIEL_UNMAP_CLIENT:-./build-debug/tests/unmap-client}"
readonly SHOT="$UMBRIEL_RUNTIME_DIR/floating-overhang-fade.png"
readonly REGION="440x180+440+0"

cat >> "$UMBRIEL_CONFIG" <<'EOF'

[animation]
enabled = true

[animation.overview]
duration_ms = 1000
curve = "linear"
workspace_curve = "linear"

[colors]
backdrop = "#000000FF"

[appearance]
border_width = 0
outer_border_width = 0
corner_radius = 0

[appearance.shadow]
enabled = false

[overview]
shortcuts = false
background_blur = false

[[window_rule]]
match.title = "^overhang-float$"
default_floating = true
EOF
"$UMBRIEL" msg config-reload > /dev/null

max_red() {
  "$UMBRIEL_PIXEL_PROBE" "$1" max "$REGION" | awk '{ printf "%d\n", $1 + 0.5 }'
}

FILL_COLOR=0xFFFF0000 "$CLIENT" overhang-float 400 400 > "$UMBRIEL_RUNTIME_DIR/overhang-float.log" 2>&1 &
await_window overhang-float
win_id=$(window_by_title overhang-float | jq -r .id)
"$UMBRIEL" msg window-move-to top_left 440 560 --window "$win_id" > /dev/null
"$UMBRIEL" settle

"$UMBRIEL" msg workspace-switch --index 2 > /dev/null
"$UMBRIEL" settle

# Opening overview from WS 2: at 50 ms (m_progress = 0.05), WS 1's overhanging card must be faded, not snapped in.
"$UMBRIEL" clock-freeze
"$UMBRIEL" msg overview-open > /dev/null
"$UMBRIEL" clock-advance 50
grim "$SHOT"
open_red=$(max_red "$SHOT")
if ((open_red <= 0 || open_red >= 40)); then
  echo "overhanging floating card did not fade in smoothly on overview open: max_red=$open_red at 50 ms (expected 1..39)"
  "$UMBRIEL" clock-resume
  exit 1
fi

# Settled overview: overhanging floating card is visible at full opacity.
"$UMBRIEL" clock-advance 1000
"$UMBRIEL" clock-resume
"$UMBRIEL" settle
grim "$SHOT"
settled_red=$(max_red "$SHOT")
if ((settled_red < 200)); then
  echo "overhanging floating card missing in settled overview: max_red=$settled_red (expected >= 200)"
  exit 1
fi

# Closing overview onto WS 2: at 950 ms (m_progress = 0.05), WS 1's overhanging card must have faded near zero.
"$UMBRIEL" clock-freeze
"$UMBRIEL" msg overview-close > /dev/null
"$UMBRIEL" clock-advance 950
grim "$SHOT"
close_red=$(max_red "$SHOT")
if ((close_red <= 0 || close_red >= 40)); then
  echo "overhanging floating card did not fade out smoothly near end of overview close: max_red=$close_red at 950 ms (expected 1..39)"
  "$UMBRIEL" clock-resume
  exit 1
fi

"$UMBRIEL" clock-advance 200
"$UMBRIEL" clock-resume
"$UMBRIEL" settle
grim "$SHOT"
post_red=$(max_red "$SHOT")
if ((post_red > 0)); then
  echo "overhanging floating card lingered after overview teardown: max_red=$post_red"
  exit 1
fi

# Closing from WS 1 centred onto WS 2 with a spring row scroll that outlives the zoom: teardown must not hand the
# remaining row tail to WorkspaceGroup::slideBegin() and flash WS 1's real tree back at full opacity.
sed -i 's/^duration_ms = 1000$/duration_ms = 200/; /^workspace_curve = /d' "$UMBRIEL_CONFIG"
"$UMBRIEL" msg config-reload > /dev/null
"$UMBRIEL" msg workspace-switch --index 1 > /dev/null
"$UMBRIEL" settle
"$UMBRIEL" msg overview-open > /dev/null
"$UMBRIEL" settle

"$UMBRIEL" clock-freeze
# WS 1 preview spans x=[320, 960], y=[180, 540] at 0.5 zoom; (360, 650) hits WS 2's uncovered background below the gap.
"$UMBRIEL_POINTER_CLIENT" 1280 720 move 360 650 click 272 > /dev/null
"$UMBRIEL" clock-advance 250
grim "$SHOT"
handoff_red=$(max_red "$SHOT")
"$UMBRIEL" clock-resume
"$UMBRIEL" settle
if ((handoff_red > 0)); then
  echo "WS 1 real tree flashed back in at full opacity after zoom landed: max_red=$handoff_red"
  exit 1
fi

echo "inactive workspace overhanging floating card fades smoothly on overview open and close without handoff flash (open=$open_red settled=$settled_red close=$close_red post=$post_red handoff=$handoff_red)"
