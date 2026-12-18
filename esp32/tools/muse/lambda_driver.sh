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

# Personal build module for tools/muse/board.sh, sourced only for the
# esp-mosaico profile. It owns the Personal sdkconfig fragment and external
# Azure key state, the personal overlay path, recorded fragment symbol names
# and temporary mask files. It exposes two entries:
#   lambda_driver_phase preflight <caller_dir>
#       resolve the optional Personal sdkconfig fragment and validate the
#       external Azure key fragment (owner and mode 600)
#   lambda_driver_phase overlay <root> <build_dir_var> <defaults_var>
#       append devices/sdkconfig.lambda-driver and select the -lambda build dir
#   lambda_driver_phase prepare <build_dir> <defaults_var>
#       append the Personal sdkconfig fragment and key, repair a kept generated
#       sdkconfig and record the current fragment's symbol names
#   lambda_driver_phase cleanup <build_dir>
#       remove temporary mask files
#   lambda_driver_mask_stream
#       mask the key value and SDK tokens in build output

_lambda_driver_personal_fragment=
_lambda_driver_key_file=
_lambda_driver_mask_key_tmp=
# State records only symbol names, never values or secrets. A build directory
# without it cannot know symbols from an older removed fragment; current
# fragment symbols are still repaired on the first run.
_lambda_driver_personal_state=.lambda_driver_personal_symbols

# Normalizes a fragment path relative to the caller's directory and rejects a
# semicolon, which would split SDKCONFIG_DEFAULTS.
_lambda_driver_normalize_fragment_path() {
    local caller_dir=$1 path=$2
    case $path in ""|/*) ;; *) path=$caller_dir/$path ;; esac
    case $path in *";"*) echo "a ';' in $path would split SDKCONFIG_DEFAULTS" >&2; return 1 ;; esac
    printf '%s\n' "$path"
}

_lambda_driver_preflight() {
    local caller_dir=${1:?caller directory}
    # Optional Personal sdkconfig fragment outside git, e.g. the avatar clip
    # pack path (CONFIG_MUSE_AVATAR_ANIMATIONS_PACK). LAMBDA_DRIVER_FRAGMENT
    # names another file; empty disables it. It is not secret, so it needs no
    # owner or mode check.
    _lambda_driver_personal_fragment=$(_lambda_driver_normalize_fragment_path "$caller_dir" \
        "${LAMBDA_DRIVER_FRAGMENT-$HOME/.config/lambda-driver/sdkconfig.personal}") || return 1
    [ -f "$_lambda_driver_personal_fragment" ] || _lambda_driver_personal_fragment=
    _lambda_driver_key_file=$(_lambda_driver_normalize_fragment_path "$caller_dir" \
        "${LAMBDA_TTS_KEY_FRAGMENT-$HOME/.config/lambda-driver/sdkconfig.azure_tts}") || return 1
    [ -f "$_lambda_driver_key_file" ] || { _lambda_driver_key_file=; return 0; }
    local uid owner mode stat_fields
    uid=$(id -u)
    stat_fields=$(stat -c '%u %a' "$_lambda_driver_key_file" 2>/dev/null || stat -f '%u %Lp' "$_lambda_driver_key_file" 2>/dev/null)
    owner=${stat_fields%% *}
    mode=${stat_fields##* }
    if [ -z "$stat_fields" ] || [ -z "$owner" ] || [ -z "$mode" ] || [ "$owner" = "$stat_fields" ]; then
        echo "cannot read owner and mode of Azure TTS key file $_lambda_driver_key_file" >&2
        return 1
    fi
    if [ "$owner" != "$uid" ]; then
        echo "Azure TTS key file $_lambda_driver_key_file must be owned by the current user (uid $uid), not uid $owner" >&2
        return 1
    fi
    if [ "$mode" != "600" ]; then
        echo "Azure TTS key file $_lambda_driver_key_file must have mode 600 (is $mode); run: chmod 600 $_lambda_driver_key_file" >&2
        return 1
    fi
}

_lambda_driver_overlay() {
    local root=$1 build_dir_var=$2 defaults_var=$3
    local current_build_dir=${!build_dir_var} current_defaults=${!defaults_var}
    if [ -f "$root/devices/sdkconfig.lambda-driver" ]; then
        current_build_dir=$current_build_dir-lambda
        current_defaults="$current_defaults;devices/sdkconfig.lambda-driver"
    fi
    printf -v "$build_dir_var" '%s' "$current_build_dir"
    printf -v "$defaults_var" '%s' "$current_defaults"
}

# Prints the Kconfig symbol names assigned in the fragment, ignoring comment
# lines, blank lines and non-assignment text.
_lambda_driver_fragment_symbols() {
    local fragment=$1
    [ -n "$fragment" ] && [ -f "$fragment" ] || return 0
    awk '
        /^[[:space:]]*#/ || /^[[:space:]]*$/ { next }
        /^[[:space:]]*CONFIG_[A-Za-z0-9_]+=/ {
            line = $0
            sub(/^[[:space:]]*/, "", line)
            sub(/=.*/, "", line)
            print line
        }
    ' "$fragment"
}

_lambda_driver_unique_symbols() {
    awk 'NF && !seen[$0]++'
}

_lambda_driver_read_symbol_state() {
    local state=$1
    [ -f "$state" ] || return 0
    awk '/^CONFIG_[A-Za-z0-9_]+$/ && !seen[$0]++' "$state"
}

# Removes each named symbol's generated sdkconfig line, including its preceding
# "# default:" marker where present. Unrelated settings and comments stay.
_lambda_driver_drop_symbols() {
    local sdkconfig=$1 symbols=$2
    [ -f "$sdkconfig" ] || return 0
    [ -n "$symbols" ] || return 0
    awk -v remove="$symbols" '
        BEGIN {
            n = split(remove, names, " ")
            for (i = 1; i <= n; i++) drop[names[i]] = 1
        }
        function symbol_of(line,   symbol) {
            if (line ~ /^CONFIG_[A-Za-z0-9_]+=/) {
                symbol = line
                sub(/=.*/, "", symbol)
                return symbol
            }
            if (line ~ /^# CONFIG_[A-Za-z0-9_]+ is not set$/) {
                symbol = line
                sub(/^# /, "", symbol)
                sub(/ is not set$/, "", symbol)
                return symbol
            }
            return ""
        }
        function flush() { if (pending != "") { print pending; pending = "" } }
        $0 == "# default:" { flush(); pending = $0; next }
        {
            symbol = symbol_of($0)
            if (symbol != "" && (symbol in drop)) { pending = ""; next }
            flush()
            print
        }
        END { flush() }
    ' "$sdkconfig" > "$sdkconfig.tmp" &&
        mv "$sdkconfig.tmp" "$sdkconfig"
}

_lambda_driver_prepare() {
    local build_dir=$1 defaults_var=$2
    local current_defaults=${!defaults_var}
    if [ -n "$_lambda_driver_personal_fragment" ]; then
        current_defaults="$current_defaults;$_lambda_driver_personal_fragment"
        echo ">> personal sdkconfig fragment from $_lambda_driver_personal_fragment"
    fi
    [ -n "$_lambda_driver_key_file" ] && { current_defaults="$current_defaults;$_lambda_driver_key_file"; echo ">> Azure TTS key from $_lambda_driver_key_file"; }
    printf -v "$defaults_var" '%s' "$current_defaults"

    local sdkconfig=$build_dir/sdkconfig state=$build_dir/$_lambda_driver_personal_state
    local stored_key=
    if [ -f "$sdkconfig" ]; then
        stored_key=$(grep -m1 '^CONFIG_LAMBDA_TTS_AZURE_KEY=' "$sdkconfig" || true)
    fi

    local previous_symbols current_symbols combined_symbols list
    previous_symbols=$(_lambda_driver_read_symbol_state "$state")
    current_symbols=$(_lambda_driver_fragment_symbols "$_lambda_driver_personal_fragment" | _lambda_driver_unique_symbols)
    combined_symbols=$(printf '%s\n%s\n' "$previous_symbols" "$current_symbols" | _lambda_driver_unique_symbols)
    if [ -f "$sdkconfig" ] && [ -n "$combined_symbols" ]; then
        list=$(printf '%s\n' "$combined_symbols" | tr '\n' ' ')
        list=${list% }
        _lambda_driver_drop_symbols "$sdkconfig" "$list" || return 1
    fi
    if [ -n "$current_symbols" ]; then
        printf '%s\n' "$current_symbols" > "$state" && chmod 600 "$state" || return 1
    else
        rm -f "$state"
    fi

    local want_key drop=
    want_key=$(grep -hm1 '^CONFIG_LAMBDA_TTS_AZURE_KEY=' ${_lambda_driver_key_file:+"$_lambda_driver_key_file"} /dev/null || echo 'CONFIG_LAMBDA_TTS_AZURE_KEY=""')
    if [ -n "$stored_key" ]; then
        if [ -n "$_lambda_driver_key_file" ]; then
            [ "$stored_key" != "$want_key" ] && drop=1
        elif [ "$stored_key" != "$want_key" ]; then
            drop=1
        fi
    fi
    if [ -n "$drop" ]; then
        _lambda_driver_drop_symbols "$sdkconfig" CONFIG_LAMBDA_TTS_AZURE_KEY || return 1
    fi
    # Keep the previous key masked too when the fragment disappeared: a
    # private temp file in the build directory avoids putting it on argv.
    _lambda_driver_mask_key_tmp=
    if [ -z "$_lambda_driver_key_file" ] && [ -n "$stored_key" ]; then
        _lambda_driver_mask_key_tmp=$build_dir/.mask_key
        printf '%s\n' "$stored_key" > "$_lambda_driver_mask_key_tmp" || return 1
    fi
}

_lambda_driver_cleanup() {
    local build_dir=$1
    if [ -n "$_lambda_driver_mask_key_tmp" ]; then
        rm -f "$_lambda_driver_mask_key_tmp"
        _lambda_driver_mask_key_tmp=
    fi
    [ -n "$build_dir" ] && rm -f "$build_dir/.mask_key"
}

lambda_driver_phase() {
    local phase=${1:?phase}
    shift
    case $phase in
        preflight) _lambda_driver_preflight "$@" ;;
        overlay) _lambda_driver_overlay "$@" ;;
        prepare) _lambda_driver_prepare "$@" ;;
        cleanup) _lambda_driver_cleanup "$@" ;;
        *) echo "unknown personal build phase: $phase" >&2; return 2 ;;
    esac
}

# Masks the SDK token and any Azure TTS key value from idf.py's output. The
# key is read from its fragment file (or the stale-key temp file) so any key
# format is masked without putting the value on a command line or printing it.
lambda_driver_mask_stream() {
    local mask_sed='s/mgst_[A-Za-z0-9_-]{6,}/mgst_<masked>/g; s/CONFIG_LAMBDA_TTS_AZURE_KEY="[^"]*"/CONFIG_LAMBDA_TTS_AZURE_KEY="<masked>"/g; s/CONFIG_LAMBDA_TTS_AZURE_KEY=[^ ]*/CONFIG_LAMBDA_TTS_AZURE_KEY=<masked>/g'
    if [ -n "${_lambda_driver_key_file:-}" ] || [ -n "${_lambda_driver_mask_key_tmp:-}" ]; then
        awk -v keyfile="${_lambda_driver_key_file:-$_lambda_driver_mask_key_tmp}" '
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
