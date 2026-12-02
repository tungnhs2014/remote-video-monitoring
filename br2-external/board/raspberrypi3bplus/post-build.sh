#!/bin/sh

set -eu

# Buildroot installs an open-network example. Remove only that exact file;
# incremental finalization may run again after it has already been removed.
if [ -z "${TARGET_DIR:-}" ] || [ ! -d "$TARGET_DIR" ]; then
    echo "Invalid TARGET_DIR" >&2
    exit 1
fi

target_dir=$(cd "$TARGET_DIR" && pwd -P)
if [ "$target_dir" = / ]; then
    echo "Refusing to use the host root as TARGET_DIR" >&2
    exit 1
fi

config_file="$target_dir/etc/wpa_supplicant.conf"
expected_hash=3dfb3034b3da28b307616686749f685ad041a9e12ffab89e0d03712e2a35e790

if [ ! -e "$config_file" ] && [ ! -L "$config_file" ]; then
    exit 0
fi

if [ -L "$config_file" ] || [ ! -f "$config_file" ]; then
    echo "Unexpected Wi-Fi configuration type; refusing to package it" >&2
    exit 1
fi

actual_hash=$(sha256sum "$config_file" | cut -d ' ' -f 1)
if [ "$actual_hash" != "$expected_hash" ]; then
    echo "Unexpected Wi-Fi configuration; refusing to package it" >&2
    exit 1
fi

rm "$config_file"
