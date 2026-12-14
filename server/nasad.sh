#!/usr/bin/env bash
# Nasadi seznam-server na jonas-serveru (Docker + Tailscale).
#   ./server/nasad.sh               spusti nebo aktualizuje server
#   ./server/nasad.sh jonas petr    navic vytvori tokeny pro tyhle uzivatele
# Spoustet znovu po kazdem git pull, data v server/data zustanou.
set -euo pipefail
cd "$(dirname "$0")"

# Tailscale IP serveru: z .env, jinak z "tailscale ip -4" (a ulozit do .env)
touch .env
sed -i '/^SEZNAM_TOKEN=/d' .env  # stary spolecny token uz se nepouziva
IP="$(sed -n 's/^TAILSCALE_IP=//p' .env | tail -n 1)"
if [[ -z "$IP" ]]; then
    if ! IP="$(tailscale ip -4 2>/dev/null | head -n 1)" || [[ -z "$IP" ]]; then
        echo "Nejde zjistit Tailscale IP (běží tailscale?). Zapiš ji ručně do $(pwd)/.env:" >&2
        echo "    TAILSCALE_IP=100.x.y.z" >&2
        exit 1
    fi
    echo "TAILSCALE_IP=$IP" >> .env
fi
PORT="$(sed -n 's/^PORT=//p' .env | tail -n 1)"
ADRESA="http://$IP:${PORT:-3456}"

mkdir -p data
# --force-recreate: seznam-server.js je pripojeny jako soubor a git pull ho
# nahradi novym, bezici kontejner by dal videl stary
docker compose up -d --force-recreate

# bezi, kdyz bez tokenu odpovi 401
if command -v curl >/dev/null; then
    kod=""
    for _ in $(seq 1 20); do
        kod="$(curl -s -o /dev/null -w '%{http_code}' "$ADRESA/pisnicky" || true)"
        [[ "$kod" == 401 ]] && break
        sleep 0.5
    done
    if [[ "$kod" != 401 ]]; then
        echo "Server na $ADRESA neodpovídá (kód: ${kod:-žádný}). Log:" >&2
        docker compose logs --tail 20 >&2
        exit 1
    fi
    echo "Server běží na $ADRESA"
    grep -q '^HESLO=.' .env || echo "Web je vypnutý, zapneš ho řádkem HESLO=... v $(pwd)/.env a novým ./nasad.sh"
fi

for jmeno in "$@"; do
    if [[ -f data/tokeny.json ]] && grep -qF "\": \"$jmeno\"" data/tokeny.json; then
        echo "Uživatel $jmeno už token má, přeskakuji. Nový (starý dál platí):"
        echo "    docker compose exec seznam node seznam-server.js --novy-token $jmeno"
        continue
    fi
    docker compose exec -T seznam node seznam-server.js --novy-token "$jmeno"
done

if [[ ! -s data/tokeny.json ]]; then
    echo
    echo "Zatím nikdo nemá token. Vytvoř ho:  ./nasad.sh JMÉNO"
fi

cat <<KONEC

Na každém zařízení (v jeho složce playlist-sync):
    ./playlist-sync --server-url $ADRESA
    ./playlist-sync --token TOKEN_TOHO_UŽIVATELE
KONEC
