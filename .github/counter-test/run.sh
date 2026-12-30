#!/bin/bash
cd "$(dirname "$0")"
adb shell svc power stayon true; adb install -r new.apk >/dev/null
for i in 1 2 3; do
  adb logcat -c; adb shell am start -S -n com.dsrnative.countertest/com.dsrnative.app.T >/dev/null; sleep 32
  adb logcat -d -s CTEST:I AndroidRuntime:E | sed 's/^.*CTEST *: //' | tee log$i.txt
done
cp log1.txt all.txt; for i in 1 2 3; do grep -q "DONE, 0 failed" log$i.txt || exit 1; done
