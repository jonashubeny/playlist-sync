// Malý server, který drží seznam písniček (seznam.json).
// Spouští se na jonas-server:  node seznam-server.js
//
// Nastavení přes proměnné prostředí:
//   PORT          - port, výchozí 3456
//   DATA_SLOZKA   - kam ukládat seznam.json, tokeny.json, alba.json a smazane.json,
//                   výchozí složka vedle skriptu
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
//   GET  /pisnicky/smazane  -> [{ soubor, id }] smazané na webu, klient je nenahrává
//
// Web (přihlášení heslem):
//   /              alba jako dlaždice (dohledaná na Deezeru, alba.json), /?q= hledání
//   /album?id=...  písničky alba: odkaz, smazání; id=bez-alba = neotagované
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
// smazane na webu: klic souboru -> { soubor, id, smazano, smazal }; POST je
// znovu neprida, jinak by je zarizeni, ktera soubor maji, hned vratila
const SMAZANE_JSON = path.join(DATA_SLOZKA, "smazane.json");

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
const nactiSmazane = () => nactiJson(SMAZANE_JSON, {});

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

// smaze pisnicku ze seznamu a zapamatuje si ji v smazane.json;
// vrati null, nebo chybu { kod, chyba }
async function smazPisnicku(soubor, uzivatel) {
    const seznam = await nactiSeznam();
    const p = najdiPisnicku(seznam, soubor);
    if (!p) return { kod: 404, chyba: "písnička v seznamu není" };
    const smazane = await nactiSmazane();
    smazane[klicSouboru(p.soubor)] = { soubor: p.soubor, id: p.id ?? null, smazano: new Date().toISOString(), smazal: uzivatel };
    await ulozJson(SMAZANE_JSON, smazane);
    await ulozJson(SEZNAM_JSON, seznam.filter((x) => x !== p));
    console.log(`Smazána ${p.soubor} (${uzivatel})`);
    return null;
}

function pridej(seznam, nove, uzivatel, smazane) {
    // jeden cas pro cely POST
    const ted = new Date().toISOString();
    // smazane se berou jako uz ulozene, tise se preskoci
    const ids = new Set([...seznam, ...Object.values(smazane)].filter((p) => p.id).map((p) => p.id));
    const soubory = new Set([...seznam.map((p) => klicSouboru(p.soubor)), ...Object.keys(smazane)]);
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
// HTML se sklada na serveru, v prohlizeci zadny JS: otoceni dlazdice, vlna
// na tlacitku i rozbaleni pisnicky (<details>) jsou jen CSS a HTML.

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

const razeni = new Intl.Collator("cs").compare;

// pro hledani: mala pismena bez diakritiky
function proHledani(text) {
    return String(text ?? "").normalize("NFD").replace(/\p{M}/gu, "").toLowerCase();
}

function datum(iso) {
    return iso ? new Date(iso).toLocaleDateString("cs-CZ") : "";
}

function pocetPisnicek(n) {
    if (n === 1) return "1 písnička";
    if (n >= 2 && n <= 4) return `${n} písničky`;
    return `${n} písniček`;
}

// pisnicky rozdelene do alb podle alba.json. Pisnicka bez alba (Deezer ji
// nezna nebo se jeste nedohledala) jde do skupiny "bez-alba", ta se na
// zarizenich neotaguje a na YouTube se hleda jen podle nazvu.
const BEZ_ALBA = "bez-alba";

async function nactiAlba() {
    const seznam = await nactiSeznam();
    const alba = await nactiJson(ALBA_JSON, {});
    const skupiny = new Map();  // id -> { id, nazev, obal, pisnicky }
    for (const p of seznam) {
        const a = alba[klicSouboru(p.soubor)];
        const id = a?.albumId ? String(a.albumId) : BEZ_ALBA;
        if (!skupiny.has(id)) {
            skupiny.set(id, { id, nazev: id === BEZ_ALBA ? null : a.album, obal: id === BEZ_ALBA ? null : a.obal, pisnicky: [] });
        }
        skupiny.get(id).pisnicky.push({ ...p, album: skupiny.get(id).nazev });
    }
    for (const s of skupiny.values()) {
        s.pisnicky.sort((a, b) => razeni(a.nazev ?? a.soubor, b.nazev ?? b.soubor));
        s.interpret = interpretAlba(s.pisnicky);
    }
    const serazene = [...skupiny.values()]
        .filter((s) => s.id !== BEZ_ALBA)
        .sort((a, b) => razeni(a.nazev ?? "", b.nazev ?? ""));
    return { seznam, alba: serazene, bezAlba: skupiny.get(BEZ_ALBA) ?? { id: BEZ_ALBA, pisnicky: [] } };
}

// nejcastejsi interpret, pri vic ruznych "Ruzni interpreti"
function interpretAlba(pisnicky) {
    const pocty = new Map();
    for (const p of pisnicky) if (p.interpret) pocty.set(p.interpret, (pocty.get(p.interpret) ?? 0) + 1);
    if (pocty.size === 0) return "";
    if (pocty.size > 2) return "Různí interpreti";
    return [...pocty].sort((a, b) => b[1] - a[1])[0][0];
}

// Deezer: cover_medium je 250x250, na strance alba se hodi vetsi
const velkyObal = (obal) => obal?.replace("/250x250-", "/500x500-") ?? null;

// kam se vratit po uprave pisnicky: jen stranky s pisnickami na tomhle serveru
function platnyZpet(zpet) {
    try {
        const url = new URL(zpet ?? "/", "http://server");
        if (url.origin !== "http://server" || !["/", "/album"].includes(url.pathname)) return "/";
        return url.pathname + url.search;
    } catch {
        return "/";
    }
}

// kotva pisnicky v seznamu, po ulozeni se na ni stranka vrati
const kotva = (p) => "p-" + hash(klicSouboru(p.soubor)).toString("hex").slice(0, 12);

const CSS = `
:root {
    --pozadi: #f7f7f5; --plocha: #fff; --text: #1d1d1b; --sedy: #6c6c67; --cara: #e3e3de;
    --akcent: #2d5b4f; --akcent-vlna: #4f8576; --na-akcentu: #fff;
    --ok: #2c6a3d; --ok-pozadi: #e2efe4; --pozor: #8f5512; --pozor-pozadi: #f8ead6;
    --nebezpeci: #a3302b; --nebezpeci-vlna: #c95550; --zadni: #23302c;
    --polomer: 6px;
    color-scheme: light dark;
}
@media (prefers-color-scheme: dark) {
    :root {
        --pozadi: #161716; --plocha: #1f201f; --text: #e8e8e4; --sedy: #9a9a94; --cara: #333431;
        --akcent: #6fae9b; --akcent-vlna: #9bcbbd; --na-akcentu: #10201b;
        --ok: #8fd19f; --ok-pozadi: #1f3324; --pozor: #e6b06c; --pozor-pozadi: #3a2a15;
        --nebezpeci: #e0736d; --nebezpeci-vlna: #f0a29d; --zadni: #2a3a35;
    }
}
* { box-sizing: border-box; }
body { margin: 0; font: 15px/1.5 system-ui, sans-serif; background: var(--pozadi); color: var(--text); }
a { color: inherit; }
h1, h2 { line-height: 1.2; letter-spacing: -.01em; }
h2 { font-size: 1rem; margin: 2rem 0 .75rem; }
.sedy { color: var(--sedy); }
.obsah { max-width: 72rem; margin: 0 auto; padding: 1.5rem 1.25rem 4rem; }

/* hlavicka */
.hlavicka { background: var(--plocha); border-bottom: 1px solid var(--cara); }
.hlavicka .obsah { display: flex; flex-wrap: wrap; align-items: center; gap: .75rem 1.5rem; padding-top: .75rem; padding-bottom: .75rem; }
.logo { font-weight: 650; text-decoration: none; }
.hlavicka nav { display: flex; gap: 1.25rem; align-items: center; }
.hlavicka nav a { text-decoration: none; color: var(--sedy); }
.hlavicka nav a:hover, .hlavicka nav a[aria-current] { color: var(--text); }
.pocet { display: inline-block; min-width: 1.4em; padding: 0 .4em; margin-left: .25rem; border-radius: 999px;
    font-size: .75rem; text-align: center; background: var(--pozor-pozadi); color: var(--pozor); }
.hledani { display: flex; gap: .5rem; margin-left: auto; flex: 1 1 18rem; max-width: 26rem; }
.hledani input { flex: 1; }
.odhlasit { margin: 0; }

/* formulare a tlacitka; vlna po kliknuti jen pres CSS (od stredu tlacitka) */
input { font: inherit; color: inherit; background: var(--pozadi); border: 1px solid var(--cara);
    border-radius: var(--polomer); padding: .4rem .6rem; min-width: 0; }
input:focus { outline: 2px solid var(--akcent); outline-offset: -1px; }
button {
    --barva: var(--akcent); --vlna: var(--akcent-vlna);
    font: inherit; font-weight: 550; color: var(--na-akcentu); border: 0; border-radius: var(--polomer);
    padding: .4rem .9rem; cursor: pointer;
    background: var(--barva) radial-gradient(circle, transparent 1%, var(--barva) 1%) center / 15000%;
    transition: background .6s;
}
button:active { background-color: var(--vlna); background-size: 100%; transition: background 0s; }
button.tichy { --barva: var(--plocha); --vlna: var(--cara); color: var(--text); box-shadow: inset 0 0 0 1px var(--cara); }
button.nebezpecny { --barva: var(--nebezpeci); --vlna: var(--nebezpeci-vlna); color: #fff; }
button:focus-visible, a:focus-visible, summary:focus-visible { outline: 2px solid var(--akcent); outline-offset: 2px; }

/* dlazdice alb, po najeti mysi se otoci a ukazou udaje */
.alba { display: grid; grid-template-columns: repeat(auto-fill, minmax(10.5rem, 1fr)); gap: 1.75rem 1.25rem; }
.dlazdice { display: block; text-decoration: none; perspective: 900px; }
.karta { position: relative; aspect-ratio: 1; transition: transform .5s; transform-style: preserve-3d; }
.dlazdice:hover .karta, .dlazdice:focus-visible .karta { transform: rotateY(180deg); }
.strana { position: absolute; inset: 0; border-radius: var(--polomer); overflow: hidden; backface-visibility: hidden; }
.predni { background: var(--cara); }
.predni img { width: 100%; height: 100%; object-fit: cover; display: block; }
.bez-obalu { display: grid; place-items: center; height: 100%; color: var(--sedy); font-size: .85rem; padding: 1rem; text-align: center; }
.zadni { transform: rotateY(180deg); background: var(--zadni); color: #fff; padding: .9rem;
    display: flex; flex-direction: column; justify-content: flex-end; font-size: .8rem; gap: .15rem; }
/* zezadu stejny obal, rozmazany a ztmaveny, aby byl text citelny;
   scale schova svetly okraj, ktery blur dela na krajich */
.zadni .rozmazany { position: absolute; inset: 0; width: 100%; height: 100%; object-fit: cover;
    filter: blur(14px) brightness(.5) saturate(1.2); transform: scale(1.25); }
.zadni strong, .zadni span { position: relative; text-shadow: 0 1px 2px rgb(0 0 0 / .4); }
.zadni strong { font-size: .95rem; line-height: 1.25; margin-bottom: .35rem; }
.zadni span { opacity: .85; }
.popisek { margin-top: .5rem; font-size: .9rem; line-height: 1.3; }
.popisek b { display: block; font-weight: 550; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }

/* stranka alba */
.zpet { display: inline-block; margin-bottom: 1rem; color: var(--sedy); text-decoration: none; }
.zpet:hover { color: var(--text); }
.album-hlava { display: flex; gap: 1.5rem; align-items: flex-end; flex-wrap: wrap; margin-bottom: 1.5rem; }
.album-hlava img, .album-hlava .velky-obal { width: 12rem; aspect-ratio: 1; border-radius: var(--polomer); object-fit: cover; background: var(--cara); }
.album-hlava .velky-obal { display: grid; place-items: center; background: var(--pozor-pozadi); color: var(--pozor); font-weight: 550; }
.album-hlava h1 { margin: .1rem 0 .35rem; font-size: 1.8rem; }
.album-hlava p { margin: 0; }
.nadpis-male { text-transform: uppercase; font-size: .7rem; letter-spacing: .08em; color: var(--sedy); }
.vysvetleni { max-width: 40rem; }

/* seznam pisnicek, kazda se rozbali do upravy */
.pisnicky { list-style: none; margin: 0; padding: 0; background: var(--plocha); border: 1px solid var(--cara); border-radius: var(--polomer); }
.pisnicky > li + li { border-top: 1px solid var(--cara); }
.pisnicky > li:target { box-shadow: inset 3px 0 0 var(--akcent); }
.pisnicka summary { display: flex; align-items: center; gap: 1rem; padding: .6rem 1rem; cursor: pointer; list-style: none; }
.pisnicka summary::-webkit-details-marker { display: none; }
.pisnicka summary:hover { background: var(--pozadi); }
.pisnicka summary::after { content: ""; width: .45rem; height: .45rem; border: solid var(--sedy); border-width: 0 1.5px 1.5px 0;
    transform: rotate(45deg); transition: transform .2s; margin-left: .25rem; }
.pisnicka[open] summary::after { transform: rotate(225deg); }
.cislo { width: 1.5rem; color: var(--sedy); font-variant-numeric: tabular-nums; text-align: right; }
.titul { flex: 1; min-width: 0; }
.titul b { font-weight: 500; }
.titul small { display: block; color: var(--sedy); font-size: .85rem; }
.znacka { font-size: .75rem; padding: .05rem .5rem; border-radius: 999px; white-space: nowrap; text-decoration: none; }
.ma-odkaz { background: var(--ok-pozadi); color: var(--ok); }
.bez-odkazu { background: var(--pozor-pozadi); color: var(--pozor); }
.uprava { padding: .25rem 1rem 1.25rem 3.5rem; display: grid; gap: 1rem; }
.udaje { display: grid; grid-template-columns: max-content 1fr; gap: .15rem 1rem; margin: 0; font-size: .85rem; }
.udaje dt { color: var(--sedy); }
.udaje dd { margin: 0; overflow-wrap: anywhere; }
.radek { display: flex; gap: .5rem; flex-wrap: wrap; }
.radek input { flex: 1 1 16rem; }
.smazat summary { display: inline; cursor: pointer; color: var(--nebezpeci); font-size: .85rem; }
.smazat form { margin-top: .5rem; padding: .75rem; border: 1px solid var(--cara); border-radius: var(--polomer); font-size: .85rem; }
.smazat p { margin: 0 0 .6rem; }

/* ostatni */
.prazdne { color: var(--sedy); padding: 2rem 0; }
.chyba { color: var(--nebezpeci); }
.prihlaseni { max-width: 20rem; margin: 18vh auto 0; padding: 0 1.25rem; }
.prihlaseni form { display: flex; gap: .5rem; }
.prihlaseni input { flex: 1; }
table { border-collapse: collapse; background: var(--plocha); border: 1px solid var(--cara); border-radius: var(--polomer); }
td, th { text-align: left; padding: .5rem 1rem; border-bottom: 1px solid var(--cara); }
th { font-weight: 550; font-size: .85rem; color: var(--sedy); }
td form { margin: 0; }
code { background: var(--plocha); border: 1px solid var(--cara); border-radius: 4px; padding: .15rem .35rem; word-break: break-all; }

@media (prefers-reduced-motion: reduce) {
    .karta, button, .pisnicka summary::after { transition: none; }
}
@media (max-width: 40rem) {
    .alba { grid-template-columns: repeat(auto-fill, minmax(8.5rem, 1fr)); }
    .uprava { padding-left: 1rem; }
    .cislo { display: none; }
}
`;

function html(titulek, telo) {
    return `<!DOCTYPE html>
<html lang="cs">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>${h(titulek)}</title>
<style>${CSS}</style>
</head>
<body>
${telo}
</body>
</html>`;
}

// stranka s hlavickou (menu, hledani, pocet neotagovanych)
async function stranka(titulek, telo, { aktivni = "", q = "" } = {}) {
    const { bezAlba } = await nactiAlba();
    const odkaz = (adresa, text, klic) => `<a href="${adresa}"${aktivni === klic ? ' aria-current="page"' : ""}>${text}</a>`;
    const pocet = bezAlba.pisnicky.length ? `<span class="pocet">${bezAlba.pisnicky.length}</span>` : "";
    return html(titulek, `
<header class="hlavicka"><div class="obsah">
<a class="logo" href="/">Písničky</a>
<nav>
${odkaz("/", "Alba", "alba")}
${odkaz(`/album?id=${BEZ_ALBA}`, `Neotagované${pocet}`, "bez-alba")}
${odkaz("/admin", "Uživatelé", "admin")}
</nav>
<form class="hledani" action="/" role="search">
<input type="search" name="q" value="${h(q)}" placeholder="Písnička, album nebo interpret" aria-label="Hledat">
<button class="tichy">Hledat</button>
</form>
<form class="odhlasit" method="post" action="/odhlaseni"><button class="tichy">Odhlásit</button></form>
</div></header>
<main class="obsah">
${telo}
</main>`);
}

function prihlasovaciStranka(chyba = "") {
    return html("Přihlášení", `
<main class="prihlaseni">
<h1>Písničky</h1>
${chyba ? `<p class="chyba">${h(chyba)}</p>` : `<p class="sedy">Sdílený seznam písniček.</p>`}
<form method="post" action="/prihlaseni">
<input type="password" name="heslo" placeholder="Heslo" aria-label="Heslo" autofocus required>
<button>Přihlásit</button>
</form>
</main>`);
}

// dlazdice alba (neotagovane maji jen odkaz v menu, dlazdici ne)
function dlazdice(s) {
    const predni = s.obal
        ? `<img src="${h(s.obal)}" alt="" loading="lazy">`
        : `<div class="bez-obalu">Bez obalu</div>`;
    const zadniObal = s.obal ? `<img class="rozmazany" src="${h(s.obal)}" alt="" loading="lazy">` : "";
    const pridali = [...new Set(s.pisnicky.map((p) => p.pridal).filter(Boolean))];
    const posledni = s.pisnicky.map((p) => p.pridano).filter(Boolean).sort().at(-1);
    const udaje = [
        pocetPisnicek(s.pisnicky.length),
        pridali.length ? `přidal ${pridali.join(", ")}` : "",
        posledni ? `naposledy ${datum(posledni)}` : "",
    ].filter(Boolean).map((u) => `<span>${h(u)}</span>`).join("");
    return `<a class="dlazdice" href="/album?id=${encodeURIComponent(s.id)}">
<div class="karta">
<div class="strana predni">${predni}</div>
<div class="strana zadni">${zadniObal}<strong>${h(s.nazev)}</strong>${udaje}</div>
</div>
<div class="popisek"><b>${h(s.nazev)}</b><span class="sedy">${h(s.interpret)}</span></div>
</a>`;
}

function znackaOdkazu(p) {
    if (p.odkaz) return `<span class="znacka ma-odkaz">odkaz</span>`;
    // bez alba se pisnicka neotaguje a na YouTube se hleda jen podle nazvu
    if (!p.album) return `<span class="znacka bez-odkazu" title="Stáhne se podle názvu z hledání na YouTube">bez odkazu</span>`;
    return "";
}

function radekPisnicky(p, i, zpet, { sAlbem = false } = {}) {
    const udaj = (nazev, hodnota) => hodnota ? `<dt>${nazev}</dt><dd>${hodnota}</dd>` : "";
    const odkaz = p.odkaz ? `<a href="${h(p.odkaz)}" rel="noreferrer">${h(p.odkaz)}</a>` : "";
    const podtitul = [p.interpret, sAlbem ? p.album : null].filter(Boolean).map(h).join(" · ");
    return `<li id="${kotva(p)}"><details class="pisnicka">
<summary><span class="cislo">${i + 1}</span><span class="titul"><b>${h(p.nazev ?? p.soubor)}</b><small>${podtitul}</small></span>${znackaOdkazu(p)}</summary>
<div class="uprava">
<dl class="udaje">
${udaj("Soubor", h(p.soubor))}
${udaj("Odkud", p.odkud === "spotify" ? "Spotify" : "ručně přidaná")}
${udaj("Přidal", h(p.pridal))}
${udaj("Přidáno", h(datum(p.pridano)))}
${udaj("Odkaz", odkaz)}
</dl>
<form method="post" action="/pisnicka">
<input type="hidden" name="soubor" value="${h(p.soubor)}">
<input type="hidden" name="zpet" value="${h(zpet)}">
<div class="radek">
<input type="url" name="odkaz" value="${h(p.odkaz ?? "")}" placeholder="https://www.youtube.com/watch?v=…" aria-label="Odkaz">
<button>Uložit odkaz</button>
</div>
</form>
<details class="smazat"><summary>Smazat ze seznamu…</summary>
<form method="post" action="/pisnicka/smazat">
<input type="hidden" name="soubor" value="${h(p.soubor)}">
<input type="hidden" name="zpet" value="${h(zpet)}">
<p>Písnička zmizí ze seznamu a zařízení ji na server znovu nenahrají ani nestáhnou. Soubory, které už na zařízeních jsou, zůstanou.</p>
<button class="nebezpecny">Opravdu smazat</button>
</form>
</details>
</div>
</details></li>`;
}

async function strankaAlb(q) {
    const { seznam, alba, bezAlba } = await nactiAlba();
    if (q) return strankaHledani(q, alba, bezAlba);
    const dlazdice_ = alba.map(dlazdice).join("\n");
    const telo = seznam.length
        ? `<h1>Alba <span class="sedy">${alba.length}</span></h1>
<p class="sedy">${pocetPisnicek(seznam.length)} celkem</p>
<div class="alba">${dlazdice_}</div>`
        : `<h1>Alba</h1><p class="prazdne">Seznam je zatím prázdný. Písničky sem nahrají zařízení při běžném spuštění playlist-sync.</p>`;
    return stranka("Písničky", telo, { aktivni: "alba" });
}

async function strankaHledani(q, alba, bezAlba) {
    const hledany = proHledani(q);
    const sedi = (...texty) => texty.some((t) => proHledani(t).includes(hledany));
    const nalezenaAlba = alba.filter((s) => sedi(s.nazev, s.interpret));
    const pisnicky = [...alba, bezAlba].flatMap((s) => s.pisnicky)
        .filter((p) => sedi(p.nazev, p.interpret, p.album, p.soubor))
        .sort((a, b) => razeni(a.nazev ?? a.soubor, b.nazev ?? b.soubor));
    const zpet = "/?" + new URLSearchParams({ q }).toString();

    let telo = `<h1>Hledání: ${h(q)}</h1>`;
    if (!nalezenaAlba.length && !pisnicky.length) {
        telo += `<p class="prazdne">Nic nenalezeno.</p>`;
    } else {
        if (nalezenaAlba.length) {
            telo += `<h2>Alba <span class="sedy">${nalezenaAlba.length}</span></h2>
<div class="alba">${nalezenaAlba.map(dlazdice).join("\n")}</div>`;
        }
        if (pisnicky.length) {
            telo += `<h2>Písničky <span class="sedy">${pisnicky.length}</span></h2>
<ul class="pisnicky">${pisnicky.map((p, i) => radekPisnicky(p, i, zpet, { sAlbem: true })).join("\n")}</ul>`;
        }
    }
    return stranka(`Hledání: ${q}`, telo, { q });
}

async function strankaAlba(id) {
    const { alba, bezAlba } = await nactiAlba();
    const s = id === BEZ_ALBA ? bezAlba : alba.find((a) => a.id === id);
    if (!s) return null;
    const zpet = "/album?" + new URLSearchParams({ id }).toString();

    if (id === BEZ_ALBA) {
        // bez odkazu napred, ty chteji pozornost
        const pisnicky = [...s.pisnicky].sort((a, b) => !!a.odkaz - !!b.odkaz);
        const bezOdkazu = pisnicky.filter((p) => !p.odkaz).length;
        return stranka("Neotagované", `
<a class="zpet" href="/">← Všechna alba</a>
<header class="album-hlava">
<div class="velky-obal">Bez alba</div>
<div><p class="nadpis-male">Neotagované</p><h1>Bez alba</h1>
<p class="sedy">${pocetPisnicek(pisnicky.length)}, ${bezOdkazu} bez odkazu</p></div>
</header>
<p class="vysvetleni sedy">Deezer tyhle písničky nezná, takže nemají album ani obal a ostatní zařízení
je na YouTube hledají jen podle názvu souboru. Nastav jim odkaz, ať se všude stáhne stejná verze.</p>
${pisnicky.length ? `<ul class="pisnicky">${pisnicky.map((p, i) => radekPisnicky(p, i, zpet)).join("\n")}</ul>`
        : `<p class="prazdne">Všechny písničky mají album.</p>`}`, { aktivni: "bez-alba" });
    }

    const obal = s.obal ? `<img src="${h(velkyObal(s.obal))}" alt="">` : `<div class="velky-obal"></div>`;
    return stranka(s.nazev, `
<a class="zpet" href="/">← Všechna alba</a>
<header class="album-hlava">
${obal}
<div><p class="nadpis-male">Album</p><h1>${h(s.nazev)}</h1>
<p class="sedy">${h(s.interpret)}${s.interpret ? " · " : ""}${pocetPisnicek(s.pisnicky.length)}</p></div>
</header>
<ul class="pisnicky">${s.pisnicky.map((p, i) => radekPisnicky(p, i, zpet)).join("\n")}</ul>`);
}

async function strankaAdmin(novy = null) {
    const pocty = new Map();  // jmeno -> pocet tokenu
    for (const jmeno of Object.values(await nactiTokeny())) {
        pocty.set(jmeno, (pocty.get(jmeno) ?? 0) + 1);
    }
    const radky = [...pocty].map(([jmeno, pocet]) => `<tr><td>${h(jmeno)}</td><td>${pocet}</td><td>
<form method="post" action="/admin/smazat"><input type="hidden" name="jmeno" value="${h(jmeno)}"><button class="tichy">Smazat</button></form>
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
<form method="post" action="/admin/token" class="radek" style="max-width: 26rem">
<input name="jmeno" placeholder="Jméno" aria-label="Jméno" required maxlength="50">
<button>Vytvořit</button>
</form>
<p class="sedy">Pro existující jméno se přidá další token, starý dál platí.
Smazání zneplatní všechny tokeny uživatele, jeho písničky v seznamu zůstanou.</p>`, { aktivni: "admin" });
}

async function chybovaStranka(text, zpet = "/") {
    return stranka("Chyba", `<a class="zpet" href="${h(zpet)}">← Zpět</a><p class="chyba">${h(text)}</p>`);
}

function odpovezHtml(res, kod, html, hlavicky = {}) {
    res.writeHead(kod, { "Content-Type": "text/html; charset=utf-8", ...hlavicky });
    res.end(html);
}

function presmeruj(res, kam, hlavicky = {}) {
    res.writeHead(303, { Location: kam, ...hlavicky });
    res.end();
}

async function zpracujWeb(req, res, url) {
    const { pathname, searchParams } = url;
    if (!HESLO) {
        return odpovezHtml(res, 404, html("Vypnuto", `<main class="prihlaseni"><p>Web je vypnutý, nastav HESLO v server/.env.</p></main>`));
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
        return odpovezHtml(res, 200, await strankaAlb((searchParams.get("q") ?? "").trim()));
    }

    if (pathname === "/album" && req.method === "GET") {
        const stranka_ = await strankaAlba(searchParams.get("id") ?? "");
        if (!stranka_) return odpovezHtml(res, 404, await chybovaStranka("Tohle album v seznamu není."));
        return odpovezHtml(res, 200, stranka_);
    }

    if (pathname === "/pisnicka" && req.method === "POST") {
        const formular = new URLSearchParams(await prectiTelo(req));
        const soubor = formular.get("soubor") ?? "";
        const zpet = platnyZpet(formular.get("zpet"));
        const chyba = await nastavOdkaz(soubor, formular.get("odkaz") ?? "", "web");
        if (chyba) return odpovezHtml(res, chyba.kod, await chybovaStranka(chyba.chyba, zpet));
        // zpet na seznam k upravene pisnicce, znacka odkazu je hned videt
        return presmeruj(res, `${zpet}#${kotva({ soubor })}`);
    }

    if (pathname === "/pisnicka/smazat" && req.method === "POST") {
        const formular = new URLSearchParams(await prectiTelo(req));
        const zpet = platnyZpet(formular.get("zpet"));
        const chyba = await smazPisnicku(formular.get("soubor") ?? "", "web");
        if (chyba) return odpovezHtml(res, chyba.kod, await chybovaStranka(chyba.chyba, zpet));
        // album mohlo zmizet uplne, pak na hlavni stranku
        const zbyva = new URL(zpet, "http://server").pathname !== "/album"
            || await strankaAlba(new URL(zpet, "http://server").searchParams.get("id") ?? "");
        return presmeruj(res, zbyva ? zpet : "/");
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

    odpovezHtml(res, 404, await chybovaStranka("Tahle stránka neexistuje."));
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

    if (pathname === "/pisnicky/smazane") {
        if (req.method !== "GET") return odpovez(res, 404, { chyba: "neznámá adresa" });
        const smazane = Object.values(await nactiSmazane()).map(({ soubor, id }) => ({ soubor, id }));
        return odpovez(res, 200, smazane);
    }

    if (pathname !== "/pisnicky") return odpovez(res, 404, { chyba: "neznámá adresa" });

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
        const pridane = pridej(seznam, nove, uzivatel, await nactiSmazane());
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
    const url = new URL(req.url, "http://localhost");
    if (url.pathname === "/pisnicky" || url.pathname.startsWith("/pisnicky/")) return zpracujApi(req, res, url.pathname);
    return zpracujWeb(req, res, url);
}

server.listen(PORT, () => {
    console.log(`Seznam písniček běží na portu ${PORT}, data: ${SEZNAM_JSON}`);
    console.log(HESLO ? "Web zapnutý." : "Web vypnutý (chybí HESLO).");
    doplnAlba();
});
