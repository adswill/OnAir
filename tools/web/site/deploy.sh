#!/usr/bin/env bash
# Deploy a built OnAir web bundle (CI artifact "onair-web") to test.on-air.dev.
#
# Usage: tools/web/site/deploy.sh <dir-with-built-files>
#
# Files of 25 MiB or less are copied into public/ (static assets). Larger files are
# uploaded to the R2 bucket onair-web-test, which the worker serves. Then
# `npx wrangler deploy` runs. Sourcing this file only defines functions.

ASSET_LIMIT=26214400   # 25 MiB, the static-asset file size limit
BUCKET="onair-web-test"

content_type_for() {
  case "$1" in
    *.wasm) echo "application/wasm" ;;
    *.html) echo "text/html; charset=utf-8" ;;
    *.js)   echo "text/javascript; charset=utf-8" ;;
    *)      echo "application/octet-stream" ;;
  esac
}

deploy_main() {
  set -euo pipefail
  local src="${1:-}"
  if [ -z "$src" ] || [ ! -d "$src" ]; then
    echo "usage: deploy.sh <dir-with-built-files>" >&2
    return 2
  fi
  if [ ! -f "$src/dect2.html" ]; then
    echo "error: $src/dect2.html not found; is this the onair-web artifact?" >&2
    return 2
  fi

  local here src_abs pub f rel size
  here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
  src_abs="$(cd "$src" && pwd)"
  pub="$here/public"

  echo "source: $src_abs"
  echo "clearing generated copies in: $pub"
  mkdir -p "$pub"
  find "$pub" -mindepth 1 -maxdepth 1 ! -name .gitkeep -exec rm -rf {} +

  while IFS= read -r -d '' f; do
    rel="${f#"$src_abs"/}"
    size=$(wc -c < "$f" | tr -d ' ')
    if [ "$size" -gt "$ASSET_LIMIT" ]; then
      case "$rel" in
        dect2.wasm|*.data) ;;
        *) echo "warning: $rel is over 25 MiB but src/worker.js does not list it as big" >&2 ;;
      esac
      echo "r2 upload: $rel ($size bytes) -> $BUCKET/$rel"
      npx wrangler r2 object put "$BUCKET/$rel" --file "$f" --remote \
        --content-type "$(content_type_for "$rel")"
    else
      mkdir -p "$pub/$(dirname "$rel")"
      cp "$f" "$pub/$rel"
      echo "asset: $rel ($size bytes) -> public/$rel"
    fi
  done < <(find "$src_abs" -type f -print0)

  # Service worker, manifest and icons from public-src/. The build id is a hash of
  # the three app files, so every build has its own cache and a changed sw.js.
  local stamp
  stamp="$(cat "$src_abs/dect2.html" "$src_abs/dect2.js" "$src_abs/dect2.wasm" | shasum -a 256 | cut -c1-12)"
  cp -R "$here/public-src/." "$pub/"
  sed "s/__BUILD_ID__/$stamp/" "$pub/sw.js" > "$pub/sw.js.tmp" && mv "$pub/sw.js.tmp" "$pub/sw.js"
  echo "service worker: build $stamp"
  # The page asks for dect2.js and dect2.wasm with the build id in the address: the edge cache keeps a copy per address (and per
  # compression; it once served a Brotli copy of the previous dect2.js with the new dect2.wasm, which stops the app at start), so a
  # page never mixes files of two builds.
  STAMP="$stamp" perl -0pi -e '
    my $v = $ENV{STAMP};
    s#src="dect2\.js"#src="dect2.js?v=$v"#;
    s#new URL\("dect2\.wasm"#new URL("dect2.wasm?v=$v"#;   # the shell downloads the module itself (progress bar)
    s#window\.Module = \{#window.Module = {\n    locateFile: function (p, prefix) { return prefix + p + (p.endsWith(".wasm") ? "?v=$v" : ""); },#;
  ' "$pub/dect2.html"
  grep -q "dect2.js?v=$stamp" "$pub/dect2.html" && grep -q "dect2.wasm?v=$stamp" "$pub/dect2.html" && grep -q "locateFile" "$pub/dect2.html" || { echo "error: could not add the build id to dect2.html" >&2; exit 1; }

  echo "deploy: npx wrangler deploy (in $here)"
  (cd "$here" && npx wrangler deploy)
}

if [ "${BASH_SOURCE[0]}" = "$0" ]; then
  deploy_main "$@"
  exit $?
fi
