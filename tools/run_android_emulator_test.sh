#!/usr/bin/env bash
set -euo pipefail

mkdir -p test-assets test-results
STREAM_TOKEN="$(openssl rand -hex 24)"

python3 tools/emulator_mjpeg_stream.py --token "$STREAM_TOKEN" --port 8765 > test-results/stream-server.log 2>&1 &
curl -fL --retry 3 --retry-delay 2 "https://github.com/cloudflare/cloudflared/releases/latest/download/cloudflared-linux-amd64" -o /tmp/cloudflared
chmod +x /tmp/cloudflared
/tmp/cloudflared tunnel --no-autoupdate --url http://127.0.0.1:8765 > test-results/cloudflared.log 2>&1 &

STREAM_HOST=""
for attempt in $(seq 1 45); do
  STREAM_HOST="$(grep -Eo 'https://[a-zA-Z0-9-]+\.trycloudflare\.com' test-results/cloudflared.log | head -n1 || true)"
  if [ -n "$STREAM_HOST" ]; then break; fi
  sleep 2
done
if [ -z "$STREAM_HOST" ]; then
  echo "ERROR: browser stream tunnel did not become ready"
  cat test-results/cloudflared.log
  exit 1
fi
STREAM_URL="${STREAM_HOST}/${STREAM_TOKEN}/"
echo "Live emulator stream established."
{
  echo "## Live Android emulator screen"
  echo
  echo "[Open the live Geometry Dash emulator stream](${STREAM_URL})"
  echo
  echo "Temporary bearer link; it works only while this workflow job is running."
} >> "$GITHUB_STEP_SUMMARY"

adb wait-for-device
adb shell getprop ro.product.cpu.abi | tee test-results/emulator-abi.txt
adb shell getprop ro.build.version.release | tee test-results/android-version.txt
adb shell getprop ro.dalvik.vm.native.bridge | tee test-results/native-bridge.txt
adb shell wm size 720x1600
adb shell wm density 269
adb install -r test-assets/Geometry_Dash_2.2081.apk
adb install -r test-assets/geode-launcher-v1.7.2.apk
adb shell monkey -p com.geode.launcher 1
sleep 25
adb shell mkdir -p /sdcard/Android/media/com.geode.launcher/game/geode/mods
adb push test-assets/geode.node-ids.geode /sdcard/Android/media/com.geode.launcher/game/geode/mods/
adb push test-assets/BetterVisuals-Android64.geode /sdcard/Android/media/com.geode.launcher/game/geode/mods/
adb shell am force-stop com.geode.launcher || true
adb shell am start -a android.intent.action.VIEW -d "geode-launcher://main/launch"
sleep 180
adb exec-out screencap -p > test-results/android15-x86-angle-screen.png
adb logcat -d -v threadtime > test-results/android15-x86-logcat.txt
adb shell getprop > test-results/android-properties.txt
adb shell dumpsys SurfaceFlinger > test-results/surfaceflinger.txt
adb shell dumpsys activity activities > test-results/activities.txt
python3 -m pip install --quiet pillow
python3 -c 'from PIL import Image, ImageStat; im=Image.open("test-results/android15-x86-angle-screen.png").convert("RGB"); w,h=im.size; crop=im.crop((int(w*.05),int(h*.08),int(w*.95),int(h*.92))); st=ImageStat.Stat(crop); var=sum(st.var)/3; ratio=sum(1 for r,g,b in crop.getdata() if max(r,g,b)>35)/(crop.width*crop.height); line=f"SCREENSHOT size={w}x{h} mean={st.mean} variance={var:.2f} non_dark_ratio={ratio:.4f}"; print(line); open("test-results/screen-check.txt","w").write(line+"\\n"); raise SystemExit(1 if var<20 or ratio<0.03 else 0)'
grep -R -i -E "tiromixo2013\.bettervisuals-gsr|FALKANA_ANGLE|ANGLE Vulkan Backend" test-results/android15-x86-logcat.txt || true
