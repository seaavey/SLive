#!/usr/bin/env bash
# Cek apakah sebuah session cookie TikTok punya akses LIVE Studio.
#
# Pemakaian:
#   scripts/tiktok-check.sh                      # tempel cookie saat diminta
#   TIKTOK_COOKIE='sessionid=...' scripts/tiktok-check.sh
#   scripts/tiktok-check.sh < cookie.txt
#
# Cookie TIDAK ditulis ke disk dan TIDAK dicetak. Skrip ini hanya memanggil
# endpoint yang sama dengan TikTok LIVE Studio (lihat docs/PROTOCOL.md di
# averagenative/tiktok-live-studio-linux). Jalur ini unofficial.

set -u

CLIENT_AID=8311
CLIENT_APP=tiktok_live_studio
CLIENT_CHANNEL=studio
CLIENT_VERSION=1.38.0
CLIENT_SDK_VERSION=1380
CLIENT_LIVE_MODE=6
UA="Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) TikTokLIVEStudio/${CLIENT_VERSION} Chrome/140.0.0.0 Electron/38.0.0 Safari/537.36"

usage() {
  cat <<'EOF'
Cek akses TikTok LIVE Studio dari session cookie web.

Pemakaian:
  scripts/tiktok-check.sh                 tempel cookie saat diminta (tidak tampil)
  TIKTOK_COOKIE='sessionid=...' scripts/tiktok-check.sh
  scripts/tiktok-check.sh < cookie.txt
  scripts/tiktok-check.sh -v               tampilkan respons JSON mentah

Env opsional:
  TIKTOK_WEBCAST_HOST   paksa host, mis. https://webcast16-normal-useast5.tiktokv.us
EOF
}

VERBOSE=0
while [ $# -gt 0 ]; do
  case "$1" in
    -h|--help) usage; exit 0 ;;
    -v|--verbose) VERBOSE=1 ;;
    *) printf 'Argumen tidak dikenal: %s\n' "$1" >&2; usage >&2; exit 2 ;;
  esac
  shift
done

die() { printf 'Error: %s\n' "$*" >&2; exit 2; }

command -v curl >/dev/null 2>&1 || die "curl tidak ditemukan"

COOKIE="${TIKTOK_COOKIE:-}"
if [ -z "$COOKIE" ]; then
  if [ -t 0 ]; then
    printf 'Tempel cookie TikTok (sessionid=...; sessionid_ss=...), lalu Enter:\n> ' >&2
    IFS= read -rs COOKIE || true
    printf '\n' >&2
  else
    IFS= read -r COOKIE || true
  fi
fi

# Rapikan: buang CR, gabungkan baris, buang prefix "Cookie:".
COOKIE="$(printf '%s' "$COOKIE" | tr -d '\r' | tr '\n' ' ' | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//' -e 's/^[Cc][Oo][Oo][Kk][Ii][Ee]:[[:space:]]*//')"
[ -n "$COOKIE" ] || die "Cookie kosong"

# Terima juga kalau yang ditempel hanya nilai sessionid (tanpa nama=).
case "$COOKIE" in
  *sessionid=*|*sessionid_ss=*) ;;
  *'='*|*';'*|*' '*) die "Cookie tidak memuat sessionid/sessionid_ss" ;;
  *) COOKIE="sessionid=${COOKIE}" ;;
esac

cookie_get() {
  local name="$1"
  printf '%s\n' "$COOKIE" | tr ';' '\n' | sed 's/^[[:space:]]*//' |
    awk -F= -v k="$name" '$1 == k { sub(/^[^=]*=/, ""); print; exit }'
}

cookie_has() {
  printf '%s\n' "$COOKIE" | tr ';' '\n' | sed 's/^[[:space:]]*//' |
    grep -q "^$1="
}

if ! cookie_has sessionid && ! cookie_has sessionid_ss; then
  die "Cookie tidak memuat sessionid/sessionid_ss"
fi

# URL-encode ringan untuk nilai cookie di header? Tidak perlu: cookie header
# dikirim apa adanya, sama seperti browser.
esc_cookie="${COOKIE//\\/\\\\}"
esc_cookie="${esc_cookie//\"/\\\"}"

COMMON_PARAMS="aid=${CLIENT_AID}&app_name=${CLIENT_APP}&channel=${CLIENT_CHANNEL}&device_platform=mac&version_code=${CLIENT_VERSION}&webcast_sdk_version=${CLIENT_SDK_VERSION}&live_mode=${CLIENT_LIVE_MODE}&language=en&app_language=en&webcast_language=en&device_id=0&install_id=0"

# GET request; hasil: body + newline + HTTP code.
http_get() {
  local url="$1"
  printf 'header = "Cookie: %s"\nheader = "User-Agent: %s"\nheader = "Accept: application/json, text/plain, */*"\nheader = "Referer: https://www.tiktok.com/"\nheader = "sdk_aid: %s"\n' \
    "$esc_cookie" "$UA" "$CLIENT_AID" |
    curl -sS -m 20 --compressed -K - -w $'\n%{http_code}' "$url" 2>&1
}

json_field() {
  # $1 = body, $2 = jq path, $3 = fallback sed key (message/prompts)
  local body="$1" path="$2"
  if command -v jq >/dev/null 2>&1; then
    printf '%s' "$body" | jq -r "${path} // empty" 2>/dev/null
  else
    case "$path" in
      .status_code) printf '%s' "$body" | sed -n 's/.*"status_code":\([-0-9]*\).*/\1/p' | head -n1 ;;
      .data.message) printf '%s' "$body" | sed -n 's/.*"message":"\([^"]*\)".*/\1/p' | head -n1 ;;
      .data.prompts) printf '%s' "$body" | sed -n 's/.*"prompts":"\([^"]*\)".*/\1/p' | head -n1 ;;
      *) printf '' ;;
    esac
  fi
}

add_host() {
  local h="${1%/}"
  [ -n "$h" ] || return 0
  local existing
  for existing in "${HOSTS[@]:-}"; do
    [ "$existing" = "$h" ] && return 0
  done
  HOSTS+=("$h")
}

IDC="$(cookie_get tt-target-idc)"
[ -n "$IDC" ] || IDC="$(cookie_get store-idc)"
IDC="$(printf '%s' "$IDC" | tr '[:upper:]' '[:lower:]')"
COUNTRY="$(cookie_get store-country-code | tr '[:upper:]' '[:lower:]')"

HOST_USEAST5="https://webcast16-normal-useast5.tiktokv.us"
HOST_USEAST8="https://webcast16-normal-useast8.tiktokv.us"
HOST_ALISG="https://webcast16-normal-c-alisg.tiktokv.com"
HOST_USEAST1A="https://webcast16-normal-c-useast1a.tiktokv.com"
HOST_NO1A="https://webcast16-normal-no1a.tiktokv.eu"
HOST_DEFAULT="https://webcast.tiktokv.com"

HOSTS=()
[ -n "${TIKTOK_WEBCAST_HOST:-}" ] && add_host "$TIKTOK_WEBCAST_HOST"
case "$IDC" in
  useast5|ttp) add_host "$HOST_USEAST5" ;;
  useast8|ttp2) add_host "$HOST_USEAST8" ;;
  alisg|sg|my) add_host "$HOST_ALISG" ;;
  useast1a|va|maliva) add_host "$HOST_USEAST1A" ;;
  no1a|ie|eu|eu-ttp|eu-ttp2|gcp|useast2a) add_host "$HOST_NO1A" ;;
esac
if [ "$COUNTRY" = "us" ]; then
  add_host "$HOST_USEAST5"
  add_host "$HOST_USEAST8"
fi
add_host "$HOST_USEAST5"
add_host "$HOST_USEAST8"
add_host "$HOST_ALISG"
add_host "$HOST_USEAST1A"
add_host "$HOST_NO1A"
add_host "$HOST_DEFAULT"

# --- Akun -----------------------------------------------------------------
printf '== Akun ==\n'
acct="$(http_get "https://www.tiktok.com/passport/web/account/info/?aid=${CLIENT_AID}&app_name=${CLIENT_APP}&device_platform=web_pc")"
acct_code="${acct##*$'\n'}"
acct_body="${acct%$'\n'*}"
if command -v jq >/dev/null 2>&1; then
  acct_user="$(printf '%s' "$acct_body" | jq -r '.data.username // empty' 2>/dev/null)"
  acct_name="$(printf '%s' "$acct_body" | jq -r '.data.screen_name // .data.name // empty' 2>/dev/null)"
  acct_uid="$(printf '%s' "$acct_body" | jq -r '.data.user_id_str // .data.user_id // empty' 2>/dev/null)"
else
  acct_user="$(printf '%s' "$acct_body" | sed -n 's/.*"username":"\([^"]*\)".*/\1/p' | head -n1)"
  acct_name="$(printf '%s' "$acct_body" | sed -n 's/.*"screen_name":"\([^"]*\)".*/\1/p' | head -n1)"
  acct_uid="$(printf '%s' "$acct_body" | sed -n 's/.*"user_id_str":"\([^"]*\)".*/\1/p' | head -n1)"
fi
if [ -n "$acct_user" ] || [ -n "$acct_uid" ]; then
  printf 'Username : @%s\n' "${acct_user:-(tidak ada)}"
  [ -n "$acct_name" ] && printf 'Nama     : %s\n' "$acct_name"
  [ -n "$acct_uid" ] && printf 'User ID  : %s\n' "$acct_uid"
else
  acct_msg="$(json_field "$acct_body" .data.message)"
  [ -n "$acct_msg" ] || acct_msg="$(json_field "$acct_body" .data.prompts)"
  printf 'Tidak bisa membaca info akun (HTTP %s%s).\n' "$acct_code" "${acct_msg:+: $acct_msg}"
fi

# --- Cek akses --------------------------------------------------------------
printf '\n== Cek akses LIVE Studio ==\n'
printf 'IDC      : %s\n' "${IDC:-(tidak ada)}"
printf 'Negara   : %s\n' "${COUNTRY:-(tidak ada)}"

FINAL_HOST=""
FINAL_BODY=""
FINAL_HTTP=""
LAST_ERR_HOST=""
LAST_ERR_HTTP=""
LAST_ERR_BODY=""
SAW_20003=0
for base in "${HOSTS[@]}"; do
  url="${base}/webcast/room/create_info/?live_studio=1&${COMMON_PARAMS}"
  resp="$(http_get "$url")"
  http_code="${resp##*$'\n'}"
  body="${resp%$'\n'*}"
  status_code="$(json_field "$body" .status_code)"
  if [ "$VERBOSE" = "1" ]; then
    printf -- '-- %s -> HTTP %s status_code=%s\n' "$base" "$http_code" "${status_code:-?}"
    [ -n "$body" ] && printf '%s\n' "$body" | head -c 1200 && printf '\n'
  fi
  if [ "$http_code" = "200" ] && [ -n "$status_code" ] && [ "$status_code" != "20003" ]; then
    FINAL_HOST="$base"
    FINAL_BODY="$body"
    FINAL_HTTP="$http_code"
    break
  fi
  if [ "$status_code" = "20003" ]; then
    SAW_20003=1
  elif [ "$http_code" != "200" ] || [ -z "$status_code" ]; then
    LAST_ERR_HOST="$base"
    LAST_ERR_HTTP="$http_code"
    LAST_ERR_BODY="$body"
  fi
done

if [ -z "$FINAL_HOST" ] && [ "$SAW_20003" = "0" ] && [ -n "$LAST_ERR_HOST" ]; then
  printf 'Host     : %s\n' "${LAST_ERR_HOST#https://}"
  printf 'HTTP %s, status_code=%s\n' "$LAST_ERR_HTTP" "${status_code:-?}"
  if [ "$LAST_ERR_HTTP" = "403" ]; then
    printf '\nHasil: HTTP 403 — host menolak session (kemungkinan region/host salah,\n'
    printf 'atau TikTok memblokir request tanpa signature untuk jaringan ini).\n'
    printf 'Coba: TIKTOK_WEBCAST_HOST=https://webcast16-normal-... scripts/tiktok-check.sh\n'
  else
    printf '\nHasil: gagal menghubungi API TikTok (HTTP %s).\n' "$LAST_ERR_HTTP"
    [ -n "$LAST_ERR_BODY" ] && printf 'Body: %s\n' "$(printf '%s' "$LAST_ERR_BODY" | head -c 300)"
  fi
  exit 4
fi

if [ -z "$FINAL_HOST" ]; then
  printf '\nHTTP 200, status_code=20003 di semua host yang menjawab.\n'
  printf 'Hasil: COOKIE TIDAK DIKENALI / KEDALUWARSA.\n'
  printf 'Login ulang di browser, lalu ambil cookie sessionid yang baru.\n'
  exit 1
fi

msg="$(json_field "$FINAL_BODY" .data.prompts)"
[ -n "$msg" ] || msg="$(json_field "$FINAL_BODY" .data.message)"

printf 'Host     : %s\n' "${FINAL_HOST#https://}"
printf 'HTTP %s, status_code=%s\n' "$FINAL_HTTP" "${status_code:-?}"
[ -n "$msg" ] && printf 'Pesan    : %s\n' "$msg"
if [ "$VERBOSE" = "1" ]; then
  printf '%s\n' "$FINAL_BODY" | head -c 2000; printf '\n'
fi

printf '\n'
case "$FINAL_HTTP:$status_code" in
  200:0)
    printf 'Hasil: AKUN PUNYA AKSES LIVE STUDIO.\n'
    printf 'Session ini bisa dipakai untuk create room dan ambil RTMP URL + stream key.\n'
    exit 0
    ;;
  200:20800)
    printf 'Hasil: BELUM PUNYA AKSES LIVE STUDIO (20800).\n'
    printf 'Ini grant terpisah dari live di aplikasi HP. Harus apply/aktifkan dulu di TikTok.\n'
    exit 3
    ;;
  200:10018)
    printf 'Hasil: AKUN TERKENA PUNISHMENT / RESTRIKSI (10018).\n'
    exit 4
    ;;
  200:2403)
    printf 'Hasil: DITOLAK TIKTOK (2403).\n'
    exit 4
    ;;
  200:30005)
    printf 'Hasil: MASIH ADA LIVE YANG BERJALAN (30005).\n'
    printf 'Hentikan dulu live yang aktif, lalu coba lagi.\n'
    exit 4
    ;;
  200:30011)
    printf 'Hasil: COVER/AVATAR ILEGAL (30011).\n'
    exit 4
    ;;
  403:*)
    printf 'Hasil: HTTP 403 — host menolak session (kemungkinan region/host salah).\n'
    printf 'Coba: TIKTOK_WEBCAST_HOST=https://webcast16-normal-... scripts/tiktok-check.sh\n'
    exit 4
    ;;
  40*:*)
    printf 'Hasil: HTTP %s.\n' "$FINAL_HTTP"
    exit 4
    ;;
  *)
    printf 'Hasil: respons tidak dikenali (HTTP %s, status_code=%s).\n' "$FINAL_HTTP" "${status_code:-?}"
    [ -n "$FINAL_BODY" ] && printf 'Body: %s\n' "$(printf '%s' "$FINAL_BODY" | head -c 500)"
    exit 4
    ;;
esac
