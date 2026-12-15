# Shared by the C and C++ sysroot builders.
readonly wasi_sdk_version=35.0
readonly wasi_sdk_build_version=35.0+m
readonly sdk=${WASI_SDK_PATH:-/work/cache/wasi-sdk-$wasi_sdk_version-x86_64-linux}
readonly wasi_sdk_libc_rev=1b72a152edb3

if [[ -n "${WASI_LIBC_SCRATCH_ROOT:-}" ]]; then
  readonly scratch=$WASI_LIBC_SCRATCH_ROOT
elif [[ -d /work/tmp && -w /work/tmp ]]; then
  readonly scratch=/work/tmp
else
  readonly scratch=${TMPDIR:-/tmp}
fi

check_sysroot_target() {
  case "$target_triple" in
    wasm32-wasip1|wasm32-wasip1-threads) ;;
    *) echo "Unsupported --target: $target_triple" >&2; exit 1 ;;
  esac
}

check_sysroot_build() {
  if [[ "$mode" == sysroot && ( -e "$output" || -L "$output" ) ]]; then
    echo "Output directory already exists: $output" >&2
    exit 1
  fi
  if [[ ! -x "$sdk/bin/clang" || $(head -n 1 "$sdk/VERSION") != "$wasi_sdk_build_version" ]] ||
      ! grep -Fxq "wasi-libc: $wasi_sdk_libc_rev" "$sdk/VERSION"; then
    echo "WASI_SDK_PATH must name wasi-sdk $wasi_sdk_build_version with wasi-libc $wasi_sdk_libc_rev" >&2
    exit 1
  fi
  local tool
  for tool in cmake ninja tar gzip sha256sum find; do
    if ! command -v "$tool" >/dev/null; then
      echo "$0 needs $tool on PATH" >&2
      exit 1
    fi
  done
  if [[ ! -d "$scratch" || ! -w "$scratch" ]]; then
    echo "Scratch root is not a writable directory: $scratch" >&2
    exit 1
  fi
}

prefix_maps() {
  printf '%s' "-ffile-prefix-map=$1=$2 -fmacro-prefix-map=$1=$2 -fdebug-prefix-map=$1=$2"
}

normalize_sysroot() {
  find "$1" -type d -exec chmod 0755 {} +
  find "$1" -type f -exec chmod 0644 {} +
}

# The input must be named sysroot, independently of its staging parent.
archive_sysroot() {
  tar --sort=name --mtime='UTC 1970-01-01 00:00:00' \
    --owner=0 --group=0 --numeric-owner --format=posix \
    --pax-option='exthdr.name=%d/PaxHeaders/%f,delete=atime,delete=ctime,delete=mtime' \
    -cf - -C "$(dirname "$1")" sysroot | gzip -n -9 > "$2"
}
