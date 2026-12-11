#!/usr/bin/env bash
# harness: outputs=1
# A pointer resize must keep the drawn window edges aligned with the pointer at compositor frame cadence, even when the
# client stops redrawing, while coalescing bursts onto the newest box, throttling in-flight floating configures, and
# unlocking on a bufferless Wayland ack (such as cell-snapped terminals across sub-cell pointer moves).
set -euo pipefail
source "$UMBRIEL_HARNESS_LIB"

readonly TITLE=resize-lag
readonly PEER_TITLE=float-peer
readonly BTN_RIGHT=273
readonly OUTPUT_W=1280
readonly OUTPUT_H=720

readonly START_W=600
readonly START_H=400
readonly START_X=300
readonly START_Y=160
readonly EDGE_X=$((START_X + START_W))
readonly EDGE_Y=$((START_Y + START_H / 2))

readonly STEP_MS=8
readonly STEPS=12
readonly STEP_PX=10

write_config() {
  capture_config
  cat >> "$UMBRIEL_CONFIG" <<'EOF'
[output.HEADLESS-1]
workspaces = 2


[colors]
backdrop = "#000000FF"

[layout]
mode = "dwindle"
gap = 0

[[window_rule]]
match.title = "^resize-lag$"
default_floating = true
default_floating_size_px = { width = 600, height = 400 }
default_position = { x = 300, y = 160, anchor = "top_left" }

[[window_rule]]
match.title = "^float-peer$"
default_floating = true
default_floating_size_px = { width = 200, height = 100 }
default_position = { x = 40, y = 40, anchor = "top_left" }
EOF
  "$UMBRIEL" msg config-reload > /dev/null
}

await_red_bbox() {
  local shot=$1 want_x=$2 want_w=$3 label=$4
  local got_x=0 got_w=0
  for _ in $(seq 40); do
    grim "$shot"
    read -r got_x _ got_w _ < <("$UMBRIEL_PIXEL_PROBE" "$shot" bbox 'r > 0.8 && g < 0.2 && b < 0.2')
    if ((got_x >= want_x - 2 && got_x <= want_x + 2 && got_w >= want_w - 2 && got_w <= want_w + 2)); then
      return 0
    fi
    sleep 0.025
  done
  echo "${label}: red frame was ${got_w}px at x=${got_x}, expected ${want_w}px at x=${want_x}" >&2
  return 1
}

stop_client() {
  local pid=$1
  kill "$pid" 2>/dev/null || true
  wait "$pid" 2>/dev/null || true
  await_window_closed "$TITLE"
}

sweep() {
  local label=$1 redraw=$2
  local client_log="$UMBRIEL_RUNTIME_DIR/client-$label.log"
  local want_w=$((START_W + STEPS * STEP_PX))
  local pinned_fifo= pinned_fd= pid=
  if [[ $redraw == none ]]; then
    pinned_fifo="$UMBRIEL_RUNTIME_DIR/$label.fifo"
    mkfifo "$pinned_fifo"
    exec {pinned_fd}<>"$pinned_fifo"
    FILL_COLOR=0xFFFF0000 FOLLOW_CONFIGURES=1 RESIZE_ON_STDIN=1 \
      "$UMBRIEL_UNMAP_CLIENT" "$TITLE" "$START_W" "$START_H" <&"$pinned_fd" > "$client_log" 2>&1 &
  else
    FILL_COLOR=0xFFFF0000 FOLLOW_CONFIGURES=1 LOG_RESIZES=1 \
      "$UMBRIEL_UNMAP_CLIENT" "$TITLE" "$START_W" "$START_H" > "$client_log" 2>&1 &
  fi
  pid=$!
  await_window "$TITLE"
  if [[ $redraw != none ]]; then
    "$UMBRIEL" settle > /dev/null
  fi
  local -a moves=()
  for ((i = 1; i <= STEPS; i++)); do
    moves+=(pause "$STEP_MS" move $((EDGE_X + i * STEP_PX)) "$EDGE_Y")
  done
  pointer_hold "$OUTPUT_W" "$OUTPUT_H" move "$EDGE_X" "$EDGE_Y" mod logo press "$BTN_RIGHT" \
    "${moves[@]}" -- release "$BTN_RIGHT" mod none
  await_red_bbox "$UMBRIEL_RUNTIME_DIR/$label-held.png" "$START_X" "$want_w" "$label"
  pointer_release
  if [[ $redraw != none ]]; then
    "$UMBRIEL" settle > /dev/null
    local resized_count
    resized_count=$(grep -c '^resized ' "$client_log" || true)
    if ((resized_count < 3)); then
      echo "${label}: expected >= 3 client resizes over ${STEPS} steps, got ${resized_count}" >&2
      exit 1
    fi
  else
    await_lines "$client_log" "resize-pending ${want_w}x${START_H}" 1 0.025
    local pending_count
    pending_count=$(grep -c '^resize-pending ' "$client_log" || true)
    if ((pending_count > 3)); then
      echo "${label}: configure throttle failed, sent ${pending_count} configures to stalled client" >&2
      exit 1
    fi
  fi
  stop_client "$pid"
  if [[ -n $pinned_fd ]]; then
    exec {pinned_fd}<&-
  fi
}

write_config

# 1. Instant and non-redrawing floating sweeps keep the held pixels at the target width while throttling stalled clients.
sweep instant redraw
sweep pinned none

# 2. A burst of moves with no pause lands on its newest box (coalescing must not lose the final target).
readonly BURST_STEPS=30
readonly BURST_W=$((START_W + BURST_STEPS * STEP_PX))
FILL_COLOR=0xFFFF0000 FOLLOW_CONFIGURES=1 \
  "$UMBRIEL_UNMAP_CLIENT" "$TITLE" "$START_W" "$START_H" > "$UMBRIEL_RUNTIME_DIR/client-burst.log" 2>&1 &
burst_pid=$!
await_window "$TITLE"
"$UMBRIEL" settle > /dev/null
burst_moves=()
for ((i = 1; i <= BURST_STEPS; i++)); do
  burst_moves+=(move $((EDGE_X + i * STEP_PX)) "$EDGE_Y")
done
pointer_hold "$OUTPUT_W" "$OUTPUT_H" move "$EDGE_X" "$EDGE_Y" mod logo press "$BTN_RIGHT" \
  "${burst_moves[@]}" -- release "$BTN_RIGHT" mod none
pointer_release
"$UMBRIEL" settle > /dev/null
await_red_bbox "$UMBRIEL_RUNTIME_DIR/burst-settled.png" "$START_X" "$BURST_W" burst
stop_client "$burst_pid"

# 3. A bufferless ack on a sub-step move releases the active-drag throttle, and a narrower client commit under the grab
# must not snap the held frame back to the client's buffer.
readonly STEP_LOG="$UMBRIEL_RUNTIME_DIR/client-stepped.log"
FILL_COLOR=0xFFFF0000 FOLLOW_CONFIGURES=1 RESIZE_STEP=50 LOG_RESIZES=1 \
  "$UMBRIEL_UNMAP_CLIENT" "$TITLE" "$START_W" "$START_H" > "$STEP_LOG" 2>&1 &
step_pid=$!
await_window "$TITLE"
"$UMBRIEL" settle > /dev/null
pointer_hold "$OUTPUT_W" "$OUTPUT_H" move "$EDGE_X" "$EDGE_Y" mod logo press "$BTN_RIGHT" \
  pause 10 move $((EDGE_X + 10)) "$EDGE_Y" \
  -- pause 10 move $((EDGE_X + 60)) "$EDGE_Y" mark stepped_grown hold release "$BTN_RIGHT" mod none
await_lines "$STEP_LOG" 'ack-same 600x400' 1 0.025
pointer_step stepped_grown
await_lines "$STEP_LOG" 'resized 650x400' 1 0.025
await_red_bbox "$UMBRIEL_RUNTIME_DIR/stepped-held.png" "$START_X" 660 stepped
pointer_release
stop_client "$step_pid"

# 4. Pointer-resizing a floatingMaximized window clears maximize state so a snapped commit retires pendingSize.
FILL_COLOR=0xFFFF0000 FOLLOW_CONFIGURES=1 RESIZE_STEP=100 \
  "$UMBRIEL_UNMAP_CLIENT" "$TITLE" "$START_W" "$START_H" > "$UMBRIEL_RUNTIME_DIR/client-max.log" 2>&1 &
max_pid=$!
await_window "$TITLE"
"$UMBRIEL" settle > /dev/null
"$UMBRIEL" msg window-toggle-maximize > /dev/null
"$UMBRIEL" settle > /dev/null
read -r mx my mw mh max_before < <("$UMBRIEL" windows --json \
  | jq -r --arg title "$TITLE" '.[] | select(.title == $title) | "\(.x) \(.y) \(.w) \(.h) \(.maximized)"')
if [[ $max_before != true ]] || ((mw <= START_W)); then
  echo "maximize setup failed: box=${mw}x${mh}+${mx}+${my} maximized=${max_before}" >&2
  exit 1
fi
max_before_shot="$UMBRIEL_RUNTIME_DIR/max-before.png"
grim "$max_before_shot"
read -r _ _ max_drawn_w _ < <("$UMBRIEL_PIXEL_PROBE" "$max_before_shot" bbox 'r > 0.8 && g < 0.2 && b < 0.2')
want_max_w=$(((max_drawn_w - 160) / 100 * 100))
"$UMBRIEL_POINTER_CLIENT" "$OUTPUT_W" "$OUTPUT_H" \
  move $((mx + mw - 10)) $((my + mh / 2)) mod logo press "$BTN_RIGHT" \
  move $((mx + mw - 170)) $((my + mh / 2)) release "$BTN_RIGHT" mod none
"$UMBRIEL" settle > /dev/null
await_red_bbox "$UMBRIEL_RUNTIME_DIR/max-resized.png" "$mx" "$want_max_w" maximized
max_after=$("$UMBRIEL" windows --json | jq -r --arg title "$TITLE" '.[] | select(.title == $title) | .maximized')
if [[ $max_after != false ]]; then
  echo "floatingMaximized pointer resize kept maximized=${max_after}" >&2
  exit 1
fi
stop_client "$max_pid"

# 5. Non-redrawing dwindle drag fills its new slot with zero gap while an unrelated floating peer still settles.
"$UMBRIEL" msg workspace-switch --index 2 > /dev/null
"$UMBRIEL" settle > /dev/null
readonly LEFT_LOG="$UMBRIEL_RUNTIME_DIR/tiled-left.log"
readonly RIGHT_LOG="$UMBRIEL_RUNTIME_DIR/tiled-right.log"
readonly PEER_LOG="$UMBRIEL_RUNTIME_DIR/float-peer.log"
left_fifo="$UMBRIEL_RUNTIME_DIR/tiled-left.fifo"
right_fifo="$UMBRIEL_RUNTIME_DIR/tiled-right.fifo"
peer_fifo="$UMBRIEL_RUNTIME_DIR/float-peer.fifo"
mkfifo "$left_fifo" "$right_fifo" "$peer_fifo"
exec {left_fd}<>"$left_fifo"
exec {right_fd}<>"$right_fifo"
exec {peer_fd}<>"$peer_fifo"
FILL_COLOR=0xFF00FF00 RESIZE_FILL_COLOR=0xFF00FF00 FOLLOW_CONFIGURES=1 RESIZE_ON_STDIN=1 \
  "$UMBRIEL_UNMAP_CLIENT" tiled-left 640 720 <&"$left_fd" > "$LEFT_LOG" 2>&1 &
left_pid=$!
await_window tiled-left
FILL_COLOR=0xFF0000FF RESIZE_FILL_COLOR=0xFF0000FF FOLLOW_CONFIGURES=1 RESIZE_ON_STDIN=1 \
  "$UMBRIEL_UNMAP_CLIENT" tiled-right 640 720 <&"$right_fd" > "$RIGHT_LOG" 2>&1 &
right_pid=$!
await_window tiled-right
await_lines "$LEFT_LOG" 'resize-pending 640x720' 1 0.025
echo r >&"$left_fd"
await_lines "$LEFT_LOG" 'resized 640x720' 1 0.025

FILL_COLOR=0xFFFF00FF FOLLOW_CONFIGURES=1 RESIZE_ON_STDIN=1 RESIZE_STEP=50 \
  "$UMBRIEL_UNMAP_CLIENT" "$PEER_TITLE" 200 100 <&"$peer_fd" > "$PEER_LOG" 2>&1 &
peer_pid=$!
await_window "$PEER_TITLE"
"$UMBRIEL" settle > /dev/null
"$UMBRIEL" msg window-set-primary-extent 0.25 > /dev/null
await_lines "$PEER_LOG" 'resize-pending 320x100' 1 0.025

tiled_moves=()
for ((i = 1; i <= STEPS; i++)); do
  tiled_moves+=(pause "$STEP_MS" move $((620 + i * STEP_PX)) 360)
done
pointer_hold "$OUTPUT_W" "$OUTPUT_H" move 620 360 mod logo press "$BTN_RIGHT" \
  "${tiled_moves[@]}" -- release "$BTN_RIGHT" mod none

tiled_shot="$UMBRIEL_RUNTIME_DIR/tiled-held.png"
tiled_black=1 tiled_green_w=0 tiled_blue_x=0
for _ in $(seq 40); do
  grim "$tiled_shot"
  tiled_black=$("$UMBRIEL_PIXEL_PROBE" "$tiled_shot" count 'r < 0.05 && g < 0.05 && b < 0.05' 100x200+650+260)
  read -r _ _ tiled_green_w _ < <("$UMBRIEL_PIXEL_PROBE" "$tiled_shot" bbox 'g > 0.8 && r < 0.2 && b < 0.2')
  read -r tiled_blue_x _ _ _ < <("$UMBRIEL_PIXEL_PROBE" "$tiled_shot" bbox 'b > 0.8 && r < 0.2 && g < 0.2')
  if ((tiled_black == 0 && tiled_green_w >= 758 && tiled_green_w <= 762 && tiled_blue_x >= 758 && tiled_blue_x <= 762)); then
    break
  fi
  sleep 0.025
done
if ((tiled_black != 0 || tiled_green_w < 758 || tiled_green_w > 762 || tiled_blue_x < 758 || tiled_blue_x > 762)); then
  pointer_release
  echo "tiled non-redrawing resize lagged/gapped while held: black_gap=$tiled_black green_w=$tiled_green_w blue_x=$tiled_blue_x" >&2
  exit 1
fi

echo r >&"$peer_fd"
await_lines "$PEER_LOG" 'resized 300x100' 1 0.025
pointer_release

await_lines "$LEFT_LOG" 'resize-pending 760x720' 1 0.025
await_lines "$RIGHT_LOG" 'resize-pending 520x720' 1 0.025
echo r >&"$left_fd"
echo r >&"$right_fd"
await_lines "$LEFT_LOG" 'resized 760x720' 1 0.025
await_lines "$RIGHT_LOG" 'resized 520x720' 1 0.025
"$UMBRIEL" settle > /dev/null

peer_shot="$UMBRIEL_RUNTIME_DIR/peer-settled.png"
grim "$peer_shot"
read -r _ _ peer_w _ < <("$UMBRIEL_PIXEL_PROBE" "$peer_shot" bbox 'r > 0.8 && g < 0.2 && b > 0.8')
if ((peer_w < 298 || peer_w > 302)); then
  echo "floating peer stayed at ${peer_w}px after committing 300x100 during a held tiled drag" >&2
  exit 1
fi

kill "$left_pid" "$right_pid" "$peer_pid" 2>/dev/null || true
wait "$left_pid" "$right_pid" "$peer_pid" 2>/dev/null || true
exec {left_fd}<&-
exec {right_fd}<&-
exec {peer_fd}<&-

echo "resize_lag ok: sweeps, burst=${BURST_W}px, stepped, maximized, tiled green_w=${tiled_green_w} blue_x=${tiled_blue_x} peer_w=${peer_w}"
