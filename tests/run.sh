#!/bin/sh
# Full session against the simulated host: run.sh BUILD FILE.ivf [channels] [drop] [client options...]
# Uses no display, no sound card and a throw-away identity.
build=$1; video=$2; channels=${3:-2}; drop=${4:-0}
[ $# -ge 4 ] && shift 4 || shift $#
dir=$(mktemp -d) || exit 1
trap 'rm -rf "$dir"' EXIT
: > "$dir/out"
"$build/fakehost" "$video" "$dir/out" "$channels" "$drop" 2> "$dir/host" & host=$!
LC_ALL=C XDG_DATA_HOME=$dir XDG_CONFIG_HOME=$dir SDL_VIDEO_DRIVER=${SDL_VIDEO_DRIVER:-offscreen} \
SDL_AUDIO_DRIVER=${SDL_AUDIO_DRIVER:-dummy} \
    "$build/natiflink" --host 127.0.0.1 --size 1920x1080 --fps 60 --stats on --verbose on \
    --channels "$channels" "$@" > "$dir/out" 2> "$dir/err" & client=$!
sleep "${SECONDS_TO_RUN:-14}"
kill -INT $client
wait $client; code=$?
wait $host; hostcode=$?
cat "$dir/host"; cat "$dir/out"
grep -E "^(video|audio)|HEVC|H\.264|AV1|fps|^decode|^loss|^screen" "$dir/err" | tail -7
grep -iE "warn|error|fatal|sanitizer|fail" "$dir/err" | sort | uniq -c | sort -rn | head -12
ls -l "$dir/natiflink" | awk 'NR>1{print $1,$NF}'
echo "client=$code host=$hostcode"
[ $code -eq 0 ] && [ $hostcode -eq 0 ]
