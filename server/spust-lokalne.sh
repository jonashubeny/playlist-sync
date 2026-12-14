#!/usr/bin/env bash
# Pusti seznam-server.js lokalne na zkouseni, s pevnym testovacim tokenem.
#   ./server/spust-lokalne.sh            # data v server/data, zustanou mezi spustenimi
#   ./server/spust-lokalne.sh --reset    # smaze seznam.json a zacne s prazdnym seznamem
# Zastaveni: Ctrl+C. Port jde zmenit pres PORT=4000 ./server/spust-lokalne.sh,
# heslo do webu (vychozi "test") pres HESLO=...
set -euo pipefail

SLOZKA="$(cd "$(dirname "$0")" && pwd)"
DATA="$SLOZKA/data"
PORT="${PORT:-3456}"
TOKEN="test-token"
HESLO="${HESLO:-test}"
JMENO="test"

if [[ "${1:-}" == "--reset" ]]; then
    rm -f "$DATA/seznam.json"
    echo "Seznam smazán, začíná se s prázdným."
fi

if ss -ltn "sport = :$PORT" | grep -q LISTEN; then
    echo "Port $PORT už něco používá (asi starý server). Vypni ho:" >&2
    echo "    pkill -f seznam-server.js" >&2
    exit 1
fi

# testovaci token pridat do tokeny.json (ostatni tokeny zustanou)
mkdir -p "$DATA"
DATA_SLOZKA="$DATA" TOKEN="$TOKEN" JMENO="$JMENO" node --input-type=module -e '
import { readFileSync, writeFileSync } from "node:fs";
import { createHash } from "node:crypto";
const soubor = process.env.DATA_SLOZKA + "/tokeny.json";
let tokeny = {};
try { tokeny = JSON.parse(readFileSync(soubor, "utf8")); } catch {}
tokeny[createHash("sha256").update(process.env.TOKEN).digest("hex")] = process.env.JMENO;
writeFileSync(soubor, JSON.stringify(tokeny, null, 2));
'

ADRESA="http://localhost:$PORT"
cat <<KONEC
Testovací token: $TOKEN   (uživatel "$JMENO")
Web: http://localhost:$PORT   (heslo "$HESLO")

Vyzkoušej v druhém terminálu:
    curl -i $ADRESA/pisnicky
    curl -H "Authorization: Bearer $TOKEN" $ADRESA/pisnicky
    curl -X POST -H "Authorization: Bearer $TOKEN" -d '[{"id":null,"nazev":"Stereoid","interpret":"Vypsana Fixa","delka":220,"soubor":"Vypsana Fixa - Stereoid.mp3","odkud":"local"}]' $ADRESA/pisnicky

Klient proti tomuhle serveru (v kořeni projektu):
    ./playlist-sync --server-url http://localhost:$PORT --token $TOKEN

KONEC

cd "$SLOZKA"
DATA_SLOZKA="$DATA" PORT="$PORT" HESLO="$HESLO" exec node seznam-server.js
