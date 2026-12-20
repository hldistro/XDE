#!/bin/sh
set -eu
umask 022

install_session=1
if [ "${1:-}" = "--no-session" ]; then
    install_session=0
    shift
fi

bin_dir=$1
data_dir=$2
launcher=${3:-}
desktop_file=${4:-}
prefix=${DESTDIR:-}/usr/local
sessions_dir=${DESTDIR:-}/usr/share/xsessions

set -- xde-wm xde-compositor xde-desktop xde-panelbar xde-notifyd \
    xde-spotlight xde-settings xde-screenshot xde-clipboardd xde-blur-showcase vane-adapter-i3

for executable do
    if [ ! -x "$bin_dir/$executable" ]; then
        printf 'Missing build artifact: %s\n' "$bin_dir/$executable" >&2
        exit 1
    fi
done

install -d -- "$prefix/bin" "$prefix/share/xde/assets" "$prefix/share/xde/config"
for executable do
    install -m 0755 -- "$bin_dir/$executable" "$prefix/bin/$executable"
done
cp -R -P -- "$data_dir/assets/." "$prefix/share/xde/assets/"
install -m 0644 -- "$data_dir/config/compositor.lua" "$prefix/share/xde/config/compositor.lua"

if [ "$install_session" -eq 1 ]; then
    install -d -- "$sessions_dir"
    install -m 0755 -- "$launcher" "$prefix/bin/xde-session"
    install -m 0644 -- "$desktop_file" "$sessions_dir/xde.desktop"
fi
