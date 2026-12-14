// Malý server, který drží seznam písniček (seznam.json).
// Spouští se na jonas-server:  node seznam-server.js
//
// Nastavení přes proměnné prostředí:
//   PORT          - port, výchozí 3456
//   DATA_SLOZKA   - kam ukládat seznam.json, tokeny.json a alba.json, výchozí složka vedle skriptu
//   HESLO         - heslo do webového rozhraní, bez něj je web vypnutý
//
// Uživatelé: tokeny.json v DATA_SLOZKA (hash tokenu -> jméno),
//   nový uživatel:  node seznam-server.js --novy-token JMENO  (nebo přes web, /admin)
//
// API (Authorization: Bearer <token>):
//   GET  /pisnicky          -> celý seznam (pole písniček)
//   POST /pisnicky  [ ... ] -> přidá písničky, které v seznamu ještě nejsou
//   POST /pisnicky/odkaz { soubor, odkaz } -> nastaví odkaz, odkud se písnička
//        stahuje (YouTube apod.), null nebo "" odkaz smaže
//
// Web (přihlášení heslem):
//   /       písničky po albech s obaly (alba dohledaná na Deezeru, alba.json),
//           /?bez-odkazu jen písničky bez alba a bez odkazu
//   /pisnicka?soubor=...  detail písničky, nastavení odkazu
//   /admin  tokeny uživatelů: vytvořit, smazat

import { createServer } from "node:http";
import { readFile, writeFile, rename, mkdir } from "node:fs/promises";
import { createHash, randomBytes, timingSafeEqual } from "node:crypto";
import { parseArgs } from "node:util";
import path from "node:path";

const PORT = Number(process.env.PORT ?? 3456);
const DATA_SLOZKA = process.env.DATA_SLOZKA ?? import.meta.dirname;
const HESLO = process.env.HESLO ?? "";
const SEZNAM_JSON = path.join(DATA_SLOZKA, "seznam.json");
const TOKENY_JSON = path.join(DATA_SLOZKA, "tokeny.json");
const ALBA_JSON = path.join(DATA_SLOZKA, "alba.json");

await mkdir(DATA_SLOZKA, { recursive: true });

async function nactiJson(soubor, vychozi) {
    try {
        return JSON.parse(await readFile(soubor, "utf8"));
    } catch (chyba) {
        if (chyba.code === "ENOENT") return vychozi;
        throw chyba;
    }
}

const nactiSeznam = () => nactiJson(SEZNAM_JSON, []);
// cte se pri kazdem pozadavku, aby novy uzivatel nepotreboval restart
const nactiTokeny = () => nactiJson(TOKENY_JSON, {});

// zapis pres docasny soubor, aby se pri vypadku proudu nerozbil soubor napul
async function ulozJson(soubor, data) {
    const docasny = soubor + ".tmp";
    await writeFile(docasny, JSON.stringify(data, null, 2), "utf8");
    await rename(docasny, soubor);
}

function hash(text) {
    return createHash("sha256").update(text).digest();
}

function hashTokenu(token) {
    return hash(token).toString("hex");
}

// vytvori token pro uzivatele, ulozi jeho hash a vrati ho (vic se nezobrazi)
async function novyToken(jmeno) {
    const token = randomBytes(32).toString("base64url");
    const tokeny = await nactiTokeny();
    tokeny[hashTokenu(token)] = jmeno;
    await ulozJson(TOKENY_JSON, tokeny);
    return token;
}

// jmeno uzivatele podle hlavicky "Authorization: Bearer <token>", jinak null
async function overUzivatele(req) {
    const [typ, token] = (req.headers.authorization ?? "").split(" ");
    if (typ !== "Bearer" || !token) return null;
    const tokeny = await nactiTokeny();
    return tokeny[hashTokenu(token)] ?? null;
}

// pisnicka je v seznamu, kdyz sedi Spotify ID nebo nazev souboru
function klicSouboru(soubor) {
    return soubor.toLowerCase();
}

function platnySoubor(soubor) {
    return typeof soubor === "string"
        && soubor.length > 4
        && soubor.toLowerCase().endsWith(".mp3")
        && !soubor.startsWith(".")
        && !soubor.includes("/")
        && !soubor.includes("\0");
}

// odkaz, odkud se pisnicka stahuje: jen http(s) adresa, klient ji preda yt-dlp
function platnyOdkaz(odkaz) {
    if (typeof odkaz !== "string" || odkaz.length > 2000) return false;
    try {
        const url = new URL(odkaz);
        return url.protocol === "https:" || url.protocol === "http:";
    } catch {
        return false;
    }
}

function najdiPisnicku(seznam, soubor) {
    if (typeof soubor !== "string") return null;
    return seznam.find((p) => klicSouboru(p.soubor) === klicSouboru(soubor)) ?? null;
}

// nastavi nebo smaze (null, "") odkaz pisnicky a ulozi seznam;
// vrati null, nebo chybu { kod, chyba } (kod jako HTTP status)
async function nastavOdkaz(soubor, odkaz, uzivatel) {
    const novy = typeof odkaz === "string" ? odkaz.trim() : odkaz;
    if (novy && !platnyOdkaz(novy)) return { kod: 400, chyba: "odkaz musí být adresa http:// nebo https://" };
    const seznam = await nactiSeznam();
    const p = najdiPisnicku(seznam, soubor);
    if (!p) return { kod: 404, chyba: "písnička v seznamu není" };
    p.odkaz = novy || null;
    await ulozJson(SEZNAM_JSON, seznam);
    console.log(`Odkaz ${p.soubor}: ${p.odkaz ?? "smazán"} (${uzivatel})`);
    return null;
}

function pridej(seznam, nove, uzivatel) {
    // jeden cas pro cely POST
    const ted = new Date().toISOString();
    const ids = new Set(seznam.filter((p) => p.id).map((p) => p.id));
    const soubory = new Set(seznam.map((p) => klicSouboru(p.soubor)));
    const pridane = [];

    for (const p of nove) {
        // bez nazvu souboru nevime, jak ji ulozit -> preskocit; jen obycejne
        // jmeno souboru, zadne cesty ("../", "/")
        if (!platnySoubor(p?.soubor)) continue;
        if ((p.id && ids.has(p.id)) || soubory.has(klicSouboru(p.soubor))) continue;

        const pisnicka = {
            id: p.id ?? null,
            nazev: p.nazev ?? null,
            interpret: p.interpret ?? null,
            delka: p.delka ?? null,
            soubor: p.soubor,
            odkud: p.odkud ?? null,
            odkaz: platnyOdkaz(p.odkaz) ? p.odkaz : null,
            pridano: ted,
            pridal: uzivatel,
        };
        seznam.push(pisnicka);
        pridane.push(pisnicka);
        if (pisnicka.id) ids.add(pisnicka.id);
        soubory.add(klicSouboru(pisnicka.soubor));
    }
    return pridane;
}

// ========== alba ==========
// alba.json: klic souboru -> { albumId, album, obal }, dohledane na Deezeru
// stejnym dotazem jako v klientovi ("Interpret Nazev" bez zavorek). Pisnicka,
// kterou Deezer nezna, ma vsechno null a znovu se nehleda.

async function najdiAlbum(p) {
    const nazev = (p.nazev ?? "").replace(/[([][^)\]]*[)\]]/g, "");
    const dotaz = `${p.interpret ?? ""} ${nazev}`.trim();
    const odpoved = await fetch(
        "https://api.deezer.com/search?limit=1&q=" + encodeURIComponent(dotaz),
        { signal: AbortSignal.timeout(10_000) },
    );
    if (!odpoved.ok) throw new Error(`Deezer vrátil ${odpoved.status}`);
    const data = await odpoved.json();
    // napr. prekrocena kvota, zkusi se to priste
    if (data.error) throw new Error(`Deezer: ${data.error.message ?? data.error.code}`);
    const album = data.data?.[0]?.album;
    return { albumId: album?.id ?? null, album: album?.title ?? null, obal: album?.cover_medium ?? null };
}

// bezi na pozadi mimo frontu pozadavku, alba.json zapisuje jen ona;
// spusti se pri startu, po POSTu a pri zobrazeni webu
let albaBezi = false;
let albaZnovu = false;

async function doplnAlba() {
    albaZnovu = true;
    if (albaBezi) return;
    albaBezi = true;
    try {
        while (albaZnovu) {
            albaZnovu = false;
            const alba = await nactiJson(ALBA_JSON, {});
            const chybi = (await nactiSeznam()).filter((p) => !(klicSouboru(p.soubor) in alba));
            try {
                for (const [i, p] of chybi.entries()) {
                    alba[klicSouboru(p.soubor)] = await najdiAlbum(p);
                    if (i % 25 === 24) await ulozJson(ALBA_JSON, alba);
                }
            } finally {
                if (chybi.length > 0) await ulozJson(ALBA_JSON, alba);
            }
        }
    } catch (chyba) {
        console.error(`Dohledání alb: ${chyba.message}`);
    } finally {
        albaBezi = false;
    }
}

// ========== web ==========

// relace prihlasenych prohlizecu, restart serveru je odhlasi
const relace = new Set();

function idRelace(req) {
    const cookie = (req.headers.cookie ?? "").split(";").map((c) => c.trim());
    return cookie.find((c) => c.startsWith("relace="))?.slice("relace=".length) ?? "";
}

function spravneHeslo(heslo) {
    return timingSafeEqual(hash(heslo), hash(HESLO));
}

function h(text) {
    return String(text ?? "").replace(/[&<>"']/g, (z) => `&#${z.charCodeAt(0)};`);
}

function stranka(titulek, telo, prihlasenUzivatel = true) {
    const menu = prihlasenUzivatel
        ? `<nav><a href="/">Písničky</a> <a href="/admin">Uživatelé</a>
           <form method="post" action="/odhlaseni"><button>Odhlásit</button></form></nav>`
        : "";
    return `<!DOCTYPE html>
<html lang="cs">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>${h(titulek)}</title>
<style>
body { font: 16px/1.4 system-ui, sans-serif; max-width: 48rem; margin: 1rem auto; padding: 0 1rem; }
nav { display: flex; gap: 1rem; align-items: center; border-bottom: 1px solid #ccc; padding-bottom: .5rem; }
nav form { margin-left: auto; }
.album { display: flex; gap: 1rem; margin: 1.5rem 0; }
.album img, .album .obal { width: 100px; height: 100px; flex: none; background: #ddd; }
.album h2 { font-size: 1rem; margin: 0 0 .25rem; }
.album ul { margin: 0; padding: 0; list-style: none; }
.sedy { color: #777; }
.album li a { color: inherit; text-decoration: none; }
.album li a:hover { text-decoration: underline; }
.znacka { font-size: .8rem; padding: 0 .35rem; border-radius: .25rem; white-space: nowrap; }
.ma-odkaz { background: #d8f0d8; color: #1b5e20; }
.bez-odkazu { background: #fde2c8; color: #8a4500; }
.chyba { color: #b00020; }
input[type=url] { width: 100%; box-sizing: border-box; }
td, th { text-align: left; padding: .25rem 1rem .25rem 0; }
code { background: #eee; padding: .25rem; word-break: break-all; }
</style>
</head>
<body>
${menu}
${telo}
</body>
</html>`;
}

function prihlasovaciStranka(chyba = "") {
    return stranka("Přihlášení", `
<h1>Seznam písniček</h1>
${chyba ? `<p>${h(chyba)}</p>` : ""}
<form method="post" action="/prihlaseni">
<input type="password" name="heslo" autofocus required>
<button>Přihlásit</button>
</form>`, false);
}

// pisnicku, kterou Deezer nezna (nema album, neotaguje se), klient na YouTube
// hleda jen podle nazvu souboru a muze stahnout neco jineho; ta chce odkaz.
// Jeste nedohledane album se bere jako chybejici.
const chybiOdkaz = (p, alba) => !p.odkaz && !alba[klicSouboru(p.soubor)]?.albumId;

function znackaOdkazu(p, alba) {
    if (p.odkaz) return `<a class="znacka ma-odkaz" href="${h(p.odkaz)}" rel="noreferrer" title="${h(p.odkaz)}">odkaz</a>`;
    if (chybiOdkaz(p, alba)) return `<span class="znacka bez-odkazu" title="Stáhne se podle názvu z YouTube hledání">bez odkazu</span>`;
    return "";
}

const adresaPisnicky = (p, zpet) =>
    "/pisnicka?" + new URLSearchParams({ soubor: p.soubor, zpet }).toString();

// kam se vratit po ulozeni odkazu: jen stranka s pisnickami
function platnyZpet(zpet) {
    return zpet === "/?bez-odkazu" ? zpet : "/";
}

async function strankaPisnicek(jenBezOdkazu) {
    const seznam = await nactiSeznam();
    const alba = await nactiJson(ALBA_JSON, {});
    const bezOdkazu = seznam.filter((p) => chybiOdkaz(p, alba)).length;
    const zobrazene = jenBezOdkazu ? seznam.filter((p) => chybiOdkaz(p, alba)) : seznam;
    const zpet = jenBezOdkazu ? "/?bez-odkazu" : "/";

    const skupiny = new Map();  // albumId -> { album, obal, pisnicky }
    for (const p of zobrazene) {
        const a = alba[klicSouboru(p.soubor)] ?? {};
        const klic = a.albumId ?? "";
        if (!skupiny.has(klic)) skupiny.set(klic, { album: a.album, obal: a.obal, pisnicky: [] });
        skupiny.get(klic).pisnicky.push(p);
    }

    const razeni = new Intl.Collator("cs").compare;
    const nazevPisnicky = (p) => p.nazev ?? p.soubor;
    // nezname album az na konec
    const serazene = [...skupiny.values()].sort((a, b) =>
        (a.album == null) - (b.album == null) || razeni(a.album ?? "", b.album ?? ""));

    const html = serazene.map((s) => {
        s.pisnicky.sort((a, b) => razeni(nazevPisnicky(a), nazevPisnicky(b)));
        const obal = s.obal ? `<img src="${h(s.obal)}" alt="" loading="lazy">` : `<div class="obal"></div>`;
        const pisnicky = s.pisnicky.map((p) =>
            `<li><a href="${h(adresaPisnicky(p, zpet))}">${h(nazevPisnicky(p))}</a> <span class="sedy">${h(p.interpret)}</span> ${znackaOdkazu(p, alba)}</li>`).join("\n");
        return `<div class="album">${obal}<div><h2>${h(s.album ?? "Neznámé album")}</h2><ul>${pisnicky}</ul></div></div>`;
    }).join("\n");

    const filtr = jenBezOdkazu
        ? `<p>Bez alba a bez odkazu: ${bezOdkazu}. <a href="/">Zobrazit všechny</a></p>`
        : `<p><a href="/?bez-odkazu">Bez alba a bez odkazu: ${bezOdkazu}</a></p>`;
    return stranka("Písničky", `<h1>Písničky <span class="sedy">(${seznam.length})</span></h1>\n${filtr}\n${html}`);
}

async function strankaPisnicky(soubor, zpet, chyba = "") {
    const p = najdiPisnicku(await nactiSeznam(), soubor);
    if (!p) return null;
    const alba = await nactiJson(ALBA_JSON, {});
    const radek = (nazev, hodnota) => hodnota ? `<tr><th>${nazev}</th><td>${h(hodnota)}</td></tr>` : "";
    const odkaz = p.odkaz
        ? `<p>Odkaz: <a href="${h(p.odkaz)}" rel="noreferrer">${h(p.odkaz)}</a></p>`
        : `<p>${chybiOdkaz(p, alba) ? `<span class="znacka bez-odkazu">bez odkazu</span> ` : ""}Odkaz není nastavený,
ostatní zařízení písničku hledají na YouTube podle názvu.</p>`;
    return stranka(p.soubor, `
<p><a href="${h(zpet)}">← zpět</a></p>
<h1>${h(p.nazev ?? p.soubor)}</h1>
<table>
${radek("Interpret", p.interpret)}
${radek("Soubor", p.soubor)}
${radek("Odkud", p.odkud === "spotify" ? "Spotify" : "ručně přidaná")}
${radek("Přidal", p.pridal)}
${radek("Přidáno", p.pridano && new Date(p.pridano).toLocaleString("cs-CZ"))}
</table>
${odkaz}
${chyba ? `<p class="chyba">${h(chyba)}</p>` : ""}
<form method="post" action="/pisnicka">
<input type="hidden" name="soubor" value="${h(p.soubor)}">
<input type="hidden" name="zpet" value="${h(zpet)}">
<p><input type="url" name="odkaz" value="${h(p.odkaz ?? "")}" placeholder="https://www.youtube.com/watch?v=..."></p>
<button>Uložit odkaz</button>
</form>
<p class="sedy">Odkaz platí pro stahování na ostatních zařízeních (<code>--server</code>).
Prázdné pole odkaz smaže. Na zařízeních, kde už písnička je, se nic nezmění.</p>`);
}

async function strankaAdmin(novy = null) {
    const pocty = new Map();  // jmeno -> pocet tokenu
    for (const jmeno of Object.values(await nactiTokeny())) {
        pocty.set(jmeno, (pocty.get(jmeno) ?? 0) + 1);
    }
    const radky = [...pocty].map(([jmeno, pocet]) => `<tr><td>${h(jmeno)}</td><td>${pocet}</td><td>
<form method="post" action="/admin/smazat"><input type="hidden" name="jmeno" value="${h(jmeno)}"><button>Smazat</button></form>
</td></tr>`).join("\n");

    const token = novy ? `
<p>Token pro uživatele ${h(novy.jmeno)}, víckrát se nezobrazí:</p>
<p><code>${h(novy.token)}</code></p>
<p>Na zařízení: <code>./playlist-sync --token ${h(novy.token)}</code></p>` : "";

    return stranka("Uživatelé", `
<h1>Uživatelé</h1>
${token}
<table>
<tr><th>Jméno</th><th>Tokenů</th><th></th></tr>
${radky}
</table>
<h2>Nový token</h2>
<form method="post" action="/admin/token">
<input name="jmeno" placeholder="jméno" required maxlength="50">
<button>Vytvořit</button>
</form>
<p class="sedy">Pro existující jméno se přidá další token, starý dál platí.
Smazání zneplatní všechny tokeny uživatele, jeho písničky v seznamu zůstanou.</p>`);
}

function odpovezHtml(res, kod, html, hlavicky = {}) {
    res.writeHead(kod, { "Content-Type": "text/html; charset=utf-8", ...hlavicky });
    res.end(html);
}

function presmeruj(res, kam, hlavicky = {}) {
    res.writeHead(303, { Location: kam, ...hlavicky });
    res.end();
}

async function zpracujWeb(req, res, pathname) {
    if (!HESLO) {
        return odpovezHtml(res, 404, stranka("Vypnuto", "<p>Web je vypnutý, nastav HESLO v server/.env.</p>", false));
    }

    if (pathname === "/prihlaseni" && req.method === "POST") {
        const heslo = new URLSearchParams(await prectiTelo(req)).get("heslo") ?? "";
        if (!spravneHeslo(heslo)) {
            return odpovezHtml(res, 401, prihlasovaciStranka("Špatné heslo."));
        }
        const id = randomBytes(32).toString("base64url");
        relace.add(id);
        return presmeruj(res, "/", {
            "Set-Cookie": `relace=${id}; HttpOnly; SameSite=Strict; Path=/; Max-Age=${30 * 24 * 3600}`,
        });
    }

    if (!relace.has(idRelace(req))) return odpovezHtml(res, 401, prihlasovaciStranka());

    if (pathname === "/odhlaseni" && req.method === "POST") {
        relace.delete(idRelace(req));
        return presmeruj(res, "/", { "Set-Cookie": "relace=; Path=/; Max-Age=0" });
    }

    if (pathname === "/" && req.method === "GET") {
        doplnAlba();
        const jenBezOdkazu = new URL(req.url, "http://localhost").searchParams.has("bez-odkazu");
        return odpovezHtml(res, 200, await strankaPisnicek(jenBezOdkazu));
    }

    if (pathname === "/pisnicka" && req.method === "GET") {
        const parametry = new URL(req.url, "http://localhost").searchParams;
        const html = await strankaPisnicky(parametry.get("soubor"), platnyZpet(parametry.get("zpet")));
        if (!html) return odpovezHtml(res, 404, stranka("Nenalezeno", "<p>Tahle písnička v seznamu není.</p>"));
        return odpovezHtml(res, 200, html);
    }

    if (pathname === "/pisnicka" && req.method === "POST") {
        const formular = new URLSearchParams(await prectiTelo(req));
        const soubor = formular.get("soubor") ?? "";
        const zpet = platnyZpet(formular.get("zpet"));
        const chyba = await nastavOdkaz(soubor, formular.get("odkaz") ?? "", "web");
        if (chyba) {
            const html = await strankaPisnicky(soubor, zpet, chyba.chyba);
            if (!html) return odpovezHtml(res, 404, stranka("Nenalezeno", "<p>Tahle písnička v seznamu není.</p>"));
            return odpovezHtml(res, chyba.kod, html);
        }
        // zpet na seznam, u pisnicky je hned videt znacka odkazu
        return presmeruj(res, zpet);
    }

    if (pathname === "/admin" && req.method === "GET") {
        return odpovezHtml(res, 200, await strankaAdmin());
    }

    if (pathname === "/admin/token" && req.method === "POST") {
        const jmeno = (new URLSearchParams(await prectiTelo(req)).get("jmeno") ?? "").trim();
        if (!jmeno) return presmeruj(res, "/admin");
        const token = await novyToken(jmeno);
        console.log(`Nový token pro ${jmeno} (přes web)`);
        return odpovezHtml(res, 200, await strankaAdmin({ jmeno, token }));
    }

    if (pathname === "/admin/smazat" && req.method === "POST") {
        const jmeno = new URLSearchParams(await prectiTelo(req)).get("jmeno");
        const tokeny = await nactiTokeny();
        const zbyle = Object.fromEntries(Object.entries(tokeny).filter(([, j]) => j !== jmeno));
        if (Object.keys(zbyle).length !== Object.keys(tokeny).length) {
            await ulozJson(TOKENY_JSON, zbyle);
            console.log(`Smazán uživatel ${jmeno} (přes web)`);
        }
        return presmeruj(res, "/admin");
    }

    odpovezHtml(res, 404, stranka("Nenalezeno", "<p>Tahle stránka neexistuje.</p>"));
}

// ========== API ==========

function odpovez(res, kod, data) {
    res.writeHead(kod, { "Content-Type": "application/json; charset=utf-8" });
    res.end(JSON.stringify(data));
}

async function prectiTelo(req) {
    let text = "";
    for await (const kus of req) {
        text += kus;
        if (text.length > 5_000_000) throw new Error("moc velký požadavek");
    }
    return text;
}

async function zpracujApi(req, res, pathname) {
    const uzivatel = await overUzivatele(req);
    if (!uzivatel) {
        return odpovez(res, 401, { chyba: "chybí nebo neplatný token" });
    }

    if (pathname === "/pisnicky/odkaz") {
        if (req.method !== "POST") return odpovez(res, 404, { chyba: "neznámá adresa" });
        let telo;
        try {
            telo = JSON.parse(await prectiTelo(req));
        } catch {
            return odpovez(res, 400, { chyba: "tělo musí být JSON { soubor, odkaz }" });
        }
        const chyba = await nastavOdkaz(telo?.soubor, telo?.odkaz ?? null, uzivatel);
        if (chyba) return odpovez(res, chyba.kod, { chyba: chyba.chyba });
        const p = najdiPisnicku(await nactiSeznam(), telo.soubor);
        return odpovez(res, 200, { soubor: p.soubor, odkaz: p.odkaz });
    }

    if (req.method === "GET") {
        return odpovez(res, 200, await nactiSeznam());
    }

    if (req.method === "POST") {
        let nove;
        try {
            nove = JSON.parse(await prectiTelo(req));
        } catch {
            return odpovez(res, 400, { chyba: "tělo musí být JSON pole písniček" });
        }
        if (!Array.isArray(nove)) {
            return odpovez(res, 400, { chyba: "tělo musí být JSON pole písniček" });
        }
        const seznam = await nactiSeznam();
        const pridane = pridej(seznam, nove, uzivatel);
        if (pridane.length > 0) {
            await ulozJson(SEZNAM_JSON, seznam);
            console.log(`Přidáno ${pridane.length}: ${pridane.map((p) => p.soubor).join(", ")}`);
            doplnAlba();
        }
        return odpovez(res, 200, { pridano: pridane.length, celkem: seznam.length });
    }

    odpovez(res, 404, { chyba: "neznámá adresa" });
}

// ========== start ==========

// node seznam-server.js --novy-token JMENO: vytvori token, vypise ho a skonci,
// server se v tom pripade nespousti
let prepinace;
try {
    ({ values: prepinace } = parseArgs({
        options: { "novy-token": { type: "string" } },
    }));
} catch (chyba) {
    console.error(chyba.message);
    console.error("Použití: node seznam-server.js [--novy-token JMENO]");
    process.exit(1);
}

if (prepinace["novy-token"] !== undefined) {
    const jmeno = prepinace["novy-token"].trim();
    if (!jmeno) {
        console.error("Zadej jméno: node seznam-server.js --novy-token JMENO");
        process.exit(1);
    }
    const token = await novyToken(jmeno);
    console.log(`Token pro uživatele ${jmeno} (víckrát se nezobrazí, ulož si ho):`);
    console.log(token);
    process.exit(0);
}

// pozadavky zpracovavame jeden po druhem, aby se dva soucasne POSTy neprepsaly
let fronta = Promise.resolve();

const server = createServer((req, res) => {
    fronta = fronta.then(() => zpracuj(req, res)).catch((chyba) => {
        console.error(chyba);
        odpovez(res, 500, { chyba: "interní chyba serveru" });
    });
});

function zpracuj(req, res) {
    const { pathname } = new URL(req.url, "http://localhost");
    if (pathname === "/pisnicky" || pathname === "/pisnicky/odkaz") return zpracujApi(req, res, pathname);
    return zpracujWeb(req, res, pathname);
}

server.listen(PORT, () => {
    console.log(`Seznam písniček běží na portu ${PORT}, data: ${SEZNAM_JSON}`);
    console.log(HESLO ? "Web zapnutý." : "Web vypnutý (chybí HESLO).");
    doplnAlba();
});
