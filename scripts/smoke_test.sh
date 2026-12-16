#!/usr/bin/env bash
set -euo pipefail

BASE_URL="${1:-http://localhost:9999}"
SUFFIX="$(date +%s)-$$"
APELIDO="c23-${SUFFIX: -10}"
APELIDO_SPECIAL="sp-${SUFFIX: -10}"
APELIDO_NULL="nu-${SUFFIX: -10}"
TMP_HEADERS="$(mktemp)"
TMP_BODY="$(mktemp)"
trap 'rm -f "$TMP_HEADERS" "$TMP_BODY"' EXIT

assert_status() {
    local expected="$1"
    local actual="$2"
    local label="$3"
    if [[ "$actual" != "$expected" ]]; then
        echo "FAIL [$label]: expected HTTP $expected, got HTTP $actual" >&2
        cat "$TMP_BODY" >&2 || true
        exit 1
    fi
    echo "PASS [$label]: HTTP $actual"
}

echo "== Testing against $BASE_URL =="

# Initial count
status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" "$BASE_URL/contagem-pessoas")
assert_status "200" "$status" "initial contagem-pessoas"
initial_count="$(cat "$TMP_BODY")"
[[ "$initial_count" =~ ^[0-9]+$ ]] || { echo "FAIL: count is not integer: '$initial_count'" >&2; exit 1; }
echo "  initial_count=$initial_count"

# Create valid person with stack
status=$(curl -sS -D "$TMP_HEADERS" -o "$TMP_BODY" -w "%{http_code}" \
    -X POST "$BASE_URL/pessoas" \
    -H "Content-Type: application/json" \
    -d "{\"apelido\":\"$APELIDO\",\"nome\":\"José Roberto\",\"nascimento\":\"2000-10-01\",\"stack\":[\"C23\",\"Postgres\"]}")
assert_status "201" "$status" "POST /pessoas valid"

location=$(awk 'tolower($1)=="location:" {sub(/\r$/,"",$2); print $2}' "$TMP_HEADERS")
[[ "$location" =~ ^/pessoas/[0-9a-f-]{36}$ ]] || { echo "FAIL: bad Location '$location'" >&2; exit 1; }
echo "  Location=$location"

# Duplicate apelido -> 422
status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" \
    -X POST "$BASE_URL/pessoas" \
    -H "Content-Type: application/json" \
    -d "{\"apelido\":\"$APELIDO\",\"nome\":\"Outro Nome\",\"nascimento\":\"2000-10-01\"}")
assert_status "422" "$status" "POST /pessoas duplicate apelido"

# GET by ID multiple times (hits both api01 and api02 behind nginx)
for i in 1 2 3 4; do
    status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" "$BASE_URL$location")
    assert_status "200" "$status" "GET $location (#$i)"
    grep -q "\"apelido\":\"$APELIDO\"" "$TMP_BODY" || { echo "FAIL: missing apelido in body" >&2; exit 1; }
    grep -q "\"stack\":\\[\"C23\",\"Postgres\"\\]" "$TMP_BODY" || { echo "FAIL: missing stack in body" >&2; exit 1; }
done

# Create person with null stack
status=$(curl -sS -D "$TMP_HEADERS" -o "$TMP_BODY" -w "%{http_code}" \
    -X POST "$BASE_URL/pessoas" \
    -H "Content-Type: application/json" \
    -d "{\"apelido\":\"$APELIDO_NULL\",\"nome\":\"Ana Null\",\"nascimento\":\"1995-05-20\",\"stack\":null}")
assert_status "201" "$status" "POST /pessoas stack=null"
loc_null=$(awk 'tolower($1)=="location:" {sub(/\r$/,"",$2); print $2}' "$TMP_HEADERS")

status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" "$BASE_URL$loc_null")
assert_status "200" "$status" "GET stack=null"
grep -q "\"stack\":null" "$TMP_BODY" || { echo "FAIL: expected stack:null" >&2; exit 1; }

# Create person with special characters (quotes, backslash, NULL literal, %, _)
status=$(curl -sS -D "$TMP_HEADERS" -o "$TMP_BODY" -w "%{http_code}" \
    -X POST "$BASE_URL/pessoas" \
    -H "Content-Type: application/json" \
    -d "{\"apelido\":\"$APELIDO_SPECIAL\",\"nome\":\"Pct 100%_test\",\"nascimento\":\"1992-02-29\",\"stack\":[\"NULL\",\"a\\\"b\\\\c\"]}")
assert_status "201" "$status" "POST /pessoas special chars"
loc_special=$(awk 'tolower($1)=="location:" {sub(/\r$/,"",$2); print $2}' "$TMP_HEADERS")

status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" "$BASE_URL$loc_special")
assert_status "200" "$status" "GET special chars"
grep -q "\"NULL\"" "$TMP_BODY" || { echo "FAIL: expected literal NULL string in stack" >&2; exit 1; }

# Validation error cases
status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" -X POST "$BASE_URL/pessoas" -H "Content-Type: application/json" -d '{bad')
assert_status "400" "$status" "POST malformed JSON"

status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" -X POST "$BASE_URL/pessoas" -H "Content-Type: application/json" -d '{"apelido":"ok","nome":1,"nascimento":"2000-01-01"}')
assert_status "400" "$status" "POST wrong field type"

status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" -X POST "$BASE_URL/pessoas" -H "Content-Type: application/json" -d '{"apelido":null,"nome":"Ana","nascimento":"2000-01-01"}')
assert_status "422" "$status" "POST null apelido"

status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" -X POST "$BASE_URL/pessoas" -H "Content-Type: application/json" -d '{"apelido":"d","nome":"Ana","nascimento":"2023-02-29"}')
assert_status "422" "$status" "POST invalid leap date"

# 404 cases
status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" "$BASE_URL/pessoas/00000000-0000-0000-0000-000000000000")
assert_status "404" "$status" "GET unknown UUID"

status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" "$BASE_URL/pessoas/not-a-uuid")
assert_status "404" "$status" "GET invalid UUID"

# Search cases
status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" "$BASE_URL/pessoas")
assert_status "400" "$status" "GET /pessoas without t"

status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" "$BASE_URL/pessoas?t=")
assert_status "400" "$status" "GET /pessoas with empty t"

status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" --get --data-urlencode "t=100%_test" "$BASE_URL/pessoas")
assert_status "200" "$status" "GET /pessoas escaped %/_ search"
grep -q "$APELIDO_SPECIAL" "$TMP_BODY" || { echo "FAIL: search did not find special record" >&2; exit 1; }

status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" --get --data-urlencode "t=rosé-inexistente-${SUFFIX}" "$BASE_URL/pessoas")
assert_status "200" "$status" "GET /pessoas empty search"
[[ "$(cat "$TMP_BODY")" == "[]" ]] || { echo "FAIL: expected []" >&2; exit 1; }

status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" --get --data-urlencode "t=$APELIDO" "$BASE_URL/pessoas")
assert_status "200" "$status" "GET /pessoas match apelido"
grep -q "$APELIDO" "$TMP_BODY" || { echo "FAIL: search did not match apelido" >&2; exit 1; }

# Final count must have increased by 3
status=$(curl -sS -o "$TMP_BODY" -w "%{http_code}" "$BASE_URL/contagem-pessoas")
assert_status "200" "$status" "final contagem-pessoas"
final_count="$(cat "$TMP_BODY")"
expected_count=$((initial_count + 3))
if [[ "$final_count" != "$expected_count" ]]; then
    echo "FAIL: expected count $expected_count, got $final_count" >&2
    exit 1
fi
echo "PASS [final count incremented by 3]: $final_count"
echo "== All smoke tests passed! =="
