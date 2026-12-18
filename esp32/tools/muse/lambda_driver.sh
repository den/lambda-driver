#!/bin/bash
# Copyright (c) Meta Platforms, Inc. and affiliates.
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

# Personal lambda-driver build tracked overlay, personal sdkconfig fragment
# and Azure key handling for tools/muse/board.sh. Sourced only for the
# esp-mosaico profile. The functions use and update board.sh's key_file,
# personal_fragment, B, defaults and mask_key_tmp variables:
#   lambda_driver_resolve_key   resolve + validate the external Azure key file
#                               and optional personal sdkconfig fragment
#   lambda_driver_overlay       append devices/sdkconfig.lambda-driver
#   lambda_driver_prepare_build append the personal sdkconfig fragment and
#                               key, drop a stale key
#   lambda_driver_cleanup_build remove the temporary stale-key mask file
#   lambda_driver_mask_output   mask the key value and SDK tokens in logs

# Normalizes a fragment path relative to the caller's directory and rejects a
# semicolon, which would split SDKCONFIG_DEFAULTS.
_lambda_driver_normalize_fragment_path() {
    local path=$1
    case $path in ""|/*) ;; *) path=$PWD/$path ;; esac
    case $path in *";"*) echo "a ';' in $path would split SDKCONFIG_DEFAULTS" >&2; return 1 ;; esac
    printf '%s\n' "$path"
}

lambda_driver_resolve_key() {
    # Optional personal sdkconfig fragment outside git, e.g. the avatar clip
    # pack path (CONFIG_MUSE_AVATAR_ANIMATIONS_PACK). LAMBDA_DRIVER_FRAGMENT
    # names another file; empty disables it.
    personal_fragment=$(_lambda_driver_normalize_fragment_path \
        "${LAMBDA_DRIVER_FRAGMENT-$HOME/.config/lambda-driver/sdkconfig.personal}") || return 1
    [ -f "$personal_fragment" ] || personal_fragment=
    key_file=$(_lambda_driver_normalize_fragment_path \
        "${LAMBDA_TTS_KEY_FRAGMENT-$HOME/.config/lambda-driver/sdkconfig.azure_tts}") || return 1
    [ -f "$key_file" ] || { key_file=; return 0; }
    local uid owner mode stat_fields
    uid=$(id -u)
    stat_fields=$(stat -c '%u %a' "$key_file" 2>/dev/null || stat -f '%u %Lp' "$key_file" 2>/dev/null)
    owner=${stat_fields%% *}
    mode=${stat_fields##* }
    if [ -z "$stat_fields" ] || [ -z "$owner" ] || [ -z "$mode" ] || [ "$owner" = "$stat_fields" ]; then
        echo "cannot read owner and mode of Azure TTS key file $key_file" >&2
        return 1
    fi
    if [ "$owner" != "$uid" ]; then
        echo "Azure TTS key file $key_file must be owned by the current user (uid $uid), not uid $owner" >&2
        return 1
    fi
    if [ "$mode" != "600" ]; then
        echo "Azure TTS key file $key_file must have mode 600 (is $mode); run: chmod 600 $key_file" >&2
        return 1
    fi
}

lambda_driver_overlay() {
    if [ -f "devices/sdkconfig.lambda-driver" ]; then
        B=$B-lambda
        defaults="$defaults;devices/sdkconfig.lambda-driver"
    fi
}

lambda_driver_prepare_build() {
    if [ -n "${personal_fragment:-}" ]; then
        defaults="$defaults;$personal_fragment"
        echo ">> personal sdkconfig fragment from $personal_fragment"
    fi
    [ -n "${key_file:-}" ] && { defaults="$defaults;$key_file"; echo ">> Azure TTS key from $key_file"; }
    local want_key stored_key
    want_key=$(grep -hm1 '^CONFIG_LAMBDA_TTS_AZURE_KEY=' ${key_file:+"$key_file"} /dev/null || echo 'CONFIG_LAMBDA_TTS_AZURE_KEY=""')
    stored_key=
    if [ -f "$B/sdkconfig" ]; then
        stored_key=$(grep -m1 '^CONFIG_LAMBDA_TTS_AZURE_KEY=' "$B/sdkconfig" || true)
        local drop=
        if [ -n "${key_file:-}" ]; then
            [ "$stored_key" != "$want_key" ] && drop=1
        elif [ -n "$stored_key" ] && [ "$stored_key" != "$want_key" ]; then
            drop=1
        fi
        if [ -n "$drop" ]; then
            awk -v key_want="$want_key" '
                function flush() { if (pending != "") { print pending; pending = "" } }
                $0 == "# default:" { flush(); pending = $0; next }
                /^CONFIG_LAMBDA_TTS_AZURE_KEY=/ {
                    if ($0 == key_want) { flush(); print $0; pending = "" } else pending = "";
                    next
                }
                { flush(); print }
                END { flush() }
            ' "$B/sdkconfig" > "$B/sdkconfig.tmp" &&
                mv "$B/sdkconfig.tmp" "$B/sdkconfig"
        fi
    fi
    # Keep the previous key masked too when the fragment disappeared: a
    # private temp file in the build directory avoids putting it on argv.
    mask_key_tmp=
    if [ -z "${key_file:-}" ] && [ -n "$stored_key" ]; then
        mask_key_tmp=$B/.mask_key
        printf '%s\n' "$stored_key" > "$mask_key_tmp"
    fi
}

lambda_driver_cleanup_build() {
    if [ -n "${mask_key_tmp:-}" ]; then
        rm -f "$mask_key_tmp"
        mask_key_tmp=
    fi
}

# Masks the SDK token and any Azure TTS key value from idf.py's output. The
# key is read from its fragment file (or the stale-key temp file) so any key
# format is masked without putting the value on a command line or printing it.
lambda_driver_mask_output() {
    local mask_sed='s/mgst_[A-Za-z0-9_-]{6,}/mgst_<masked>/g; s/CONFIG_LAMBDA_TTS_AZURE_KEY="[^"]*"/CONFIG_LAMBDA_TTS_AZURE_KEY="<masked>"/g; s/CONFIG_LAMBDA_TTS_AZURE_KEY=[^ ]*/CONFIG_LAMBDA_TTS_AZURE_KEY=<masked>/g'
    if [ -n "${key_file:-}" ] || [ -n "${mask_key_tmp:-}" ]; then
        awk -v keyfile="${key_file:-$mask_key_tmp}" '
            BEGIN {
                key = "";
                while ((getline line < keyfile) > 0) {
                    if (line ~ /^CONFIG_LAMBDA_TTS_AZURE_KEY="/) {
                        sub(/^CONFIG_LAMBDA_TTS_AZURE_KEY="/, "", line);
                        sub(/"$/, "", line);
                        key = line;
                        break;
                    }
                }
                close(keyfile);
            }
            {
                while (key != "" && (i = index($0, key)) > 0)
                    $0 = substr($0, 1, i - 1) "<masked>" substr($0, i + length(key));
                print;
            }
        ' | sed -E "$mask_sed"
    else
        sed -E "$mask_sed"
    fi
}
