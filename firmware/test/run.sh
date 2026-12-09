#!/bin/sh
# Builds and runs the host tests for the widget template engine (needs gcc and ESP-IDF's cJSON).
set -e
cd "$(dirname "$0")"
CJSON="${IDF_PATH:-/opt/esp/idf}/components/json/cJSON"
gcc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -O1 -fsanitize=address,undefined -I../main -I"$CJSON" \
    test_tpl.c ../main/widget_tpl.c ../main/feed.c "$CJSON/cJSON.c" -lm -o /tmp/knobbi_test_tpl
TZ=UTC0 /tmp/knobbi_test_tpl ../../widgets/tests/vectors.json
gcc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -O1 -fsanitize=address,undefined -I../main \
    -Wno-unused-parameter test_icons.c ../main/icons.c -lm -o /tmp/knobbi_test_icons
/tmp/knobbi_test_icons > /tmp/knobbi_icons.txt
if command -v node >/dev/null; then node ../../widgets/tests/icons.js /tmp/knobbi_icons.txt; fi
