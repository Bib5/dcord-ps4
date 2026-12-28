#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Runs every test on the Mac, in groups at the same time (a minute and a half). `make test` builds them
# first. The logs are in build/tests/. Those that use the app's real ports go one after another.
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.."
B=build/ui-mac
L=build/tests
mkdir -p "$L"
: > "$L/failed"

run() { # name command...
    local name=$1
    shift
    if [[ ! -x $1 && $1 != make ]]; then
        echo "MISSING  $name"
        echo "$name" >> "$L/failed"
        return
    fi
    perl -e 'alarm 150; exec @ARGV or exit 127' "$@" > "$L/$name.log" 2>&1
    local code=$?
    if [[ $code != 0 ]] || grep -aq "^FAIL" "$L/$name.log"; then
        echo "FAIL     $name (exit $code), see $L/$name.log"
        echo "$name" >> "$L/failed"
    else
        echo "ok       $name"
    fi
}

{
    run app_link "$B/app_link"
    run app_link_port "$B/app_link" port
    run app_main "$B/app_main_test"
    run app_main_focus "$B/app_main_test" focus
    run inside "$B/inside_test"
    run inside_locked "$B/inside_test" locked app/assets
    run resident "$B/resident_test"
    run leave "$B/leave_test" "$B/leave/wrapped.dylib" "$B/leave/plain.dylib"
    run start "$B/start_test"
} &
{
    run keys build/prx/keys_test
    run hook build/prx/hook_test
    run shot build/prx/shot_test
    run ingame "$B/ingame_test"
    run goodbye "$B/goodbye_test"
    run stream make -f ps4/ui/Makefile stream-test
    run share make -f ps4/ui/Makefile share-test
    run realloc "$B/realloc_test" "$B/realloc/malloc.elf"
} &
for t in dave golive sound members changes resume http_keep core_link recall login files fonts small rtp_in mic once json_trim report big_account roots lists; do
    run "$t" "$B/${t}_test"
done &
{
    for t in ogg_opus voice_note markdown member_list mixer video_dec film heap kept look; do
        run "$t" "$B/${t}_test"
    done
    for page in home servers friends dms chat channels emoji voice; do
        run "scroll_$page" "$B/scroll" $page check
    done
    run codec "$B/codec_test" build/usage/speech48.pcm build/usage/talk.ogg
    run watch make -f ps4/ui/Makefile watch-test
    run clip make -f ps4/ui/Makefile clip-test
} &
wait
# after the report's own test, which leaves one: the server that takes them (it needs Node)
command -v node > /dev/null && run reports "$(command -v node)" tools/reports/test.mjs "$B/report-sample.txt"

failed=$(wc -l < "$L/failed" | tr -d ' ')
[[ $failed == 0 ]] && echo "all tests passed" || echo "$failed failed"
[[ $failed == 0 ]]
