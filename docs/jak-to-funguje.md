# ⚙️ Jak to funguje

[← zpět na README](../README.md)

Spotify slouží jen jako seznam písniček. Samotné mp3 se stahuje z YouTube
přes `yt-dlp` a tagy se dohledávají na Deezeru, záložně na iTunes.

## Stahování

```mermaid
flowchart LR
    A[načti playlisty<br/>→ playlist.json] --> B{existuje<br/>Interpret - Název.mp3?}
    B -- ano --> X([přeskoč])
    B -- ne --> C[YouTube:<br/>Interpret - Název audio] --> D[mp3 192 kb/s] --> E[otaguj]
```

1. Načte všechny playlisty z `config.json` a uloží jejich obsah do `playlist.json`.
2. Podívá se do `slozka_mp3`, které soubory už tam jsou.
3. Každou písničku, jejíž soubor `Interpret - Název.mp3` ve složce chybí,
   najde na YouTube (`ytsearch1:Interpret - Název audio`), stáhne jako mp3
   192 kb/s a hned otaguje.

Písnička se pozná **jen podle názvu souboru**, žádný seznam stažených se nevede.
Díky tomu můžeš složku sdílet mezi víc zařízeními (Syncthing, flashka…)
a každé zařízení dotáhne jen to, co ve složce chybí. Když soubor přejmenuješ
nebo smažeš, při dalším spuštění se stáhne znovu. Znaky `/ \ : * ? " < > |`
se v názvu souboru nahrazují `_`.

## Tagování

Interpret a název se berou:

- ze Spotify, když je písnička v playlistu (v režimu `-d`/`-s` z posledního
  `playlist.json`),
- jinak z názvu souboru `Interpret1, Interpret2 - Název.mp3`.

Délku skladby zjistí `ffprobe` a pomáhá vybrat správnou verzi.

```mermaid
flowchart LR
    A[interpret + název<br/>+ délka] --> D[Deezer]
    D --> Q{dost dobrá shoda<br/>a ne kompilace?}
    Q -- ano --> W[nejlepší výsledek]
    Q -- ne --> I[iTunes] --> W
    W --> S{"skóre ≥ --min-score?"}
    S -- ano --> T[zapiš všechny tagy + cover]
    S -- ne --> N[jen interpret a název,<br/>do seznamu nenalezených]
```

Hledá se nejdřív na Deezeru. Když tam není nic dost dobrého, nebo jen
kompilace typu „Indie Hits“, zkusí se ještě iTunes.

### Skóre shody

| Složka | Body |
|---|---|
| podobnost názvu | 60 % |
| podobnost interpreta | 40 % |
| délka sedí na ±3 s | +0.05 |
| délka se liší o víc než 20 s | −0.1 |
| kompilace | −0.12 |
| každé nesedící slovo remix / live / acoustic / instrumental / remaster / version / mix | −0.15 |

Výsledek se skóre pod `--min-score` se nepoužije a písnička dostane aspoň
interpreta a název. Na konci se vypíše seznam nenalezených. Skóre je vidět ve
výpisu, např. `✓ Alan Walker - Faded | Faded (2015) [deezer, 1.05]`.

### Co se zapíše

Do mp3 se zapíše (ID3v2.3): název, interpret, interpret alba, album, rok, žánr,
číslo stopy / počet stop, číslo disku a cover 1000×1000.

Soubory, které už mají album i cover, se přeskakují (pokud není `--force`).
Po otagování v Clementine: Nástroje → Prohledat celou sbírku znovu.
