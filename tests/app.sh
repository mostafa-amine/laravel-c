#!/usr/bin/env bash
# Runs the example app for real and uses it like a browser would.
set -u
cd "$(dirname "$0")/.."

PORT=18080
TMP=$(mktemp -d)
JAR="$TMP/cookies"
LOG="$TMP/server.log"
BASE="http://localhost:$PORT"
passed=0 failed=0

LARAVEL_C_DB="$TMP/test.db" LARAVEL_C_PORT=$PORT ./laravel-c > "$LOG" 2>&1 &
SERVER=$!
trap 'kill $SERVER 2>/dev/null; wait $SERVER 2>/dev/null; rm -rf "$TMP"' EXIT

for _ in $(seq 50); do curl -s -o /dev/null "$BASE/" && break; sleep 0.1; done

# check "what it should do" <expected status> <text the page must contain> <curl arguments...>
check() {
  local name=$1 want_status=$2 want_text=$3; shift 3
  local out status
  out=$(curl -s -b "$JAR" -c "$JAR" -w '\n%{http_code} %{redirect_url}' "$@")
  status=$(tail -n1 <<<"$out" | cut -d' ' -f1)
  if [[ $status == "$want_status" && $out == *"$want_text"* ]]; then
    passed=$((passed + 1)); echo "  ok   $name"
  else
    failed=$((failed + 1)); echo "  FAIL $name (got $status, wanted $want_status with \"$want_text\")"
  fi
}

echo "Example app"
check "home page works with no posts"         200 "No posts yet"            "$BASE/"
check "guests can't open the new post page"   302 "$BASE/login"             "$BASE/posts/new"
check "guests can't publish"                  302 "$BASE/login"             -d "title=x&body=y" "$BASE/posts"
check "short password is refused"             422 "8 characters or more"    -d "name=Sam&email=sam@example.com&password=short" "$BASE/register"
check "typed name is kept after an error"     422 'value="Sam"'             -d "name=Sam&email=sam@example.com&password=short" "$BASE/register"
check "register logs you in"                  302 "$BASE/"                  -d "name=Sam&email=sam@example.com&password=longenough" "$BASE/register"
check "menu shows your name"                  200 "Sam"                     "$BASE/"
check "same email can't register twice"       422 "already has an account"  -d "name=Other&email=sam@example.com&password=longenough" "$BASE/register"
check "empty post is refused"                 422 "Please fill in"          -d "title=&body=" "$BASE/posts"
check "publishing goes to the new post"       302 "$BASE/posts/1"           --data-urlencode "title=<script>alert(1)</script> & co" -d "body=Hello" "$BASE/posts"
check "post title is shown safely"            200 "&lt;script&gt;alert(1)&lt;/script&gt; &amp; co" "$BASE/posts/1"
check "home lists the post"                   200 "/posts/1"                "$BASE/"
check "unknown post is not found"             404 "Not Found"               "$BASE/posts/999"
check "log out"                               302 "$BASE/"                  -X POST "$BASE/logout"
check "after log out the menu offers log in"  200 "Log in"                  "$BASE/"
check "wrong password is refused"             422 "Wrong email or password" -d "email=sam@example.com&password=nottheone" "$BASE/login"
check "unknown email is refused"              422 "Wrong email or password" -d "email=nobody@example.com&password=whatever1" "$BASE/login"
check "right password logs in"                302 "$BASE/"                  -d "email=sam@example.com&password=longenough" "$BASE/login"
check "logged in again"                       200 "New post"                "$BASE/"
check "unknown page is not found"             404 "Not Found"               "$BASE/nope"
check "too large a request is refused"        413 "Content Too Large"       -H "Content-Length: 99999999" -X POST "$BASE/login"

# A request that isn't HTTP at all.
if printf 'hello there\r\n\r\n' | nc -q1 localhost $PORT | head -1 | grep -q "400 Bad Request"; then
  passed=$((passed + 1)); echo "  ok   nonsense request gets 400"
else
  failed=$((failed + 1)); echo "  FAIL nonsense request gets 400"
fi

# The server must still be up, and the crash checker must have found nothing.
if kill -0 $SERVER 2>/dev/null && ! grep -qE "AddressSanitizer|runtime error|LeakSanitizer" "$LOG"; then
  passed=$((passed + 1)); echo "  ok   server stayed up with no memory errors"
else
  failed=$((failed + 1)); echo "  FAIL server crashed or had memory errors:"; cat "$LOG"
fi

echo
echo "$((passed + failed)) checks, $failed failed"
[[ $failed == 0 ]]
