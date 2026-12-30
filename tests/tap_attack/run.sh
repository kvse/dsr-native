#!/bin/sh
# Host test of the tap attacks (TapAttack.java). Needs a JDK.
set -e
here=$(cd "$(dirname "$0")" && pwd)
src="$here/../../android/app/src/main/java/com/dsrnative/app/TapAttack.java"
tmp=$(mktemp -d)
javac -d "$tmp/classes" "$src" "$here/TapAttackTest.java"
java -cp "$tmp/classes" com.dsrnative.app.TapAttackTest
rm -rf "$tmp"
