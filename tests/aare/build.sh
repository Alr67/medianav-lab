#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail

here=$(cd -- "$(dirname -- "$0")" && pwd -P)
root=$(cd -- "$here/../.." && pwd -P)
build="$root/build/aare"
deps="$build/deps"
revision=9a82bb056faf87413f98d423982bdc592669ccd6

die() {
    printf '%s\n' "$*" >&2
    exit 1
}

verify_hash() {
    printf '%s  %s\n' "$1" "$2" | sha256sum --check --quiet
}

[[ $# == 1 ]] || die "Usage: bash tests/aare/build.sh --fetch | /path/to/AARE"
[[ $(uname -sm) == 'Linux x86_64' ]] || die "The pinned protoc binary requires Linux x86_64."
[[ ! -L "$root/build" && ! -L "$build" && ! -L "$deps" ]] ||
    die "AARE build and dependency directories must be local."

if [[ $1 == --fetch ]]; then
    mkdir -p "$deps"
    stage=$(mktemp -d "$deps/.fetch.XXXXXXXX")
    trap 'rm -rf -- "$stage"' EXIT
    while read -r hash path; do
        name=${path##*/}
        if [[ -f "$deps/$name" ]] && verify_hash "$hash" "$deps/$name" 2>/dev/null; then
            continue
        fi
        curl --disable -fLsS --proto '=https' --proto-redir '=https' --retry 2 --max-time 120 \
            --output "$stage/$name" "https://repo.maven.apache.org/maven2/$path"
        verify_hash "$hash" "$stage/$name"
        mv -T -- "$stage/$name" "$deps/$name"
    done < "$here/artifacts.lock"
    exit
fi

aare=$(cd -- "$1" && pwd -P) || die "Supply an existing AARE checkout."
export GIT_NO_LAZY_FETCH=1 GIT_OPTIONAL_LOCKS=0
git_aare=(git -c core.fsmonitor=false -C "$aare")
[[ $("${git_aare[@]}" rev-parse --show-toplevel) == "$aare" &&
   $("${git_aare[@]}" rev-parse HEAD) == "$revision" ]] ||
    die "AARE checkout must be at $revision."

phone=aap/src/test/kotlin/net/prototux/aare/aap/sim/PhoneSim.kt
source_paths=(aap/src/main/kotlin aap/src/main/proto "$phone")
extra=$("${git_aare[@]}" ls-files --others -- "${source_paths[@]}")
if [[ -n $extra ]] || ! "${git_aare[@]}" diff --cached --quiet --no-ext-diff "$revision" -- "${source_paths[@]}"; then
    die "AARE JVM sources contain staged or untracked changes."
fi

# Verify the checked-out bytes against the pinned tree, including sparse checkouts.
tree=$("${git_aare[@]}" ls-tree -r --format='%(objectname) %(path)' "$revision" -- "${source_paths[@]}")
paths=() hashes=() proto_sources=() kotlin_sources=()
while read -r hash path; do
    [[ -f "$aare/$path" && ! -L "$aare/$path" ]] || die "Missing AARE source: $path"
    paths+=("$path")
    hashes+=("$hash")
    case "$path" in
        *.proto) proto_sources+=("$aare/$path") ;;
        *.kt) kotlin_sources+=("$aare/$path") ;;
    esac
done <<< "$tree"
actual=$(printf '%s\n' "${paths[@]}" | "${git_aare[@]}" hash-object --no-filters --stdin-paths)
[[ $actual == "$(printf '%s\n' "${hashes[@]}")" ]] ||
    die "AARE JVM sources differ from the pinned revision."

while read -r hash path; do
    verify_hash "$hash" "$deps/${path##*/}" ||
        die "Missing or invalid AARE dependencies. Run bash tests/aare/build.sh --fetch."
done < "$here/artifacts.lock"

stage=$(mktemp -d "$build/.compile.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
export HOME="$stage/home" TMPDIR="$stage/tmp" XDG_CACHE_HOME="$stage/home/cache"
mkdir -p "$HOME" "$TMPDIR" "$stage/generated" "$stage/classes"
jdk=${JAVA_HOME:+${JAVA_HOME%/}/bin/}
java_flags=("-Duser.home=$HOME" "-Djava.io.tmpdir=$TMPDIR")

runtime="$deps/protobuf-javalite-4.37.0.jar:$deps/kotlin-stdlib-2.5.0.jar:$deps/kotlinx-coroutines-core-jvm-1.11.0.jar"
compiler="$deps/kotlin-compiler-embeddable-2.5.0.jar:$deps/kotlin-build-tools-api-2.5.0.jar:$deps/kotlin-stdlib-2.5.0.jar:$deps/kotlin-reflect-1.6.10.jar:$deps/kotlin-daemon-embeddable-2.5.0.jar:$deps/kotlinx-coroutines-core-jvm-1.8.0.jar:$deps/annotations-23.0.0.jar"
install -m 755 -- "$deps/protoc-4.37.0-linux-x86_64.exe" "$stage/protoc"
"$stage/protoc" -I "$aare/aap/src/main/proto" --java_out="lite:$stage/generated" "${proto_sources[@]}"
mapfile -d '' java_sources < <(find "$stage/generated" -name '*.java' -print0)
"${jdk}javac" "-J${java_flags[0]}" "-J${java_flags[1]}" --release 17 -cp "$runtime" \
    -d "$stage/classes" "${java_sources[@]}"
"${jdk}java" "${java_flags[@]}" -cp "$compiler" org.jetbrains.kotlin.cli.jvm.K2JVMCompiler \
    -no-stdlib -no-reflect -Xjdk-release=17 -classpath "$stage/classes:$runtime" -d "$stage/classes" \
    "${kotlin_sources[@]}" "$here/Bench.kt"

printf '%s\n' "$build/classes:$runtime" > "$stage/classpath.txt"
rm -rf -- "$build/classes"
mv -T -- "$stage/classes" "$build/classes"
mv -T -- "$stage/classpath.txt" "$build/classpath.txt"
