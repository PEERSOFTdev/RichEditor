# RichEditor - Uživatelská příručka (Čeština)

RichEditor je lehký a přístupný textový editor pro systém Windows (Win32, klasické rozhraní pro aplikace pro pracovní plochu) určený pro prostý text. Je navržen tak, aby byl rychlý, ovládání zůstalo předvídatelné a pokročilé funkce byly soustředěny do externích nástrojů (filtrů a šablon). Editor je DPI-aware (Per-Monitor V2) a zobrazuje se ostře na displejích s vysokým rozlišením, včetně víceobrazovkových sestav s různým škálováním. Tato příručka popisuje i funkce, které nejsou na první pohled zřejmé.

## Rychlý start

Otevírejte a ukládejte jako v klasickém editoru: `Soubor -> Otevřít` (`Ctrl+O`) a `Ctrl+S`. Použijte `Soubor -> Otevřít umístění` (`Ctrl+L`) pro přímé zadání cesty k souboru nebo složce — zadáte-li složku, dialog Otevřít se zobrazí s předvolenou touto složkou; pokud cesta neexistuje, zobrazí se upozornění a cestu lze opravit přímo v dialogu. Použijte `Soubor -> Znovu načíst` (`Ctrl+R`) pro zahození neuložených změn a opětovné načtení aktuálního souboru z disku; kurzor se pokud možno vrátí na stejný řádek a sloupec, i když se obsah souboru mezitím změnil. Zalamování řádků přepnete v `Zobrazit -> Zalamování řádků` (`Ctrl+W`). Najít, nahradit a přejít na řádek najdete pod `Hledat` (`Ctrl+F`, `Ctrl+H`, `Ctrl+G`).

## Základy rozhraní a stavový řádek

### Indikátory v titulku

RichEditor stav jednoznačně oznamuje. Titulek používá:

- `*` pro neuložené změny
- `[Pouze ke čtení]` pokud je editace blokována
- `[Obnoveno]` pokud byl dokument obnoven po vypnutí
- `[Interaktivní režim]` při běžícím interaktivním filtru

### Stavový řádek

Stavový řádek je navržen pro přesnost i přístupnost. Zobrazuje **pozici** (tabulátorově přesně), **znak** pod kurzorem a **aktuálně vybraný filtr**. Pokud je soubor uložen v jiném kódování než v běžném UTF-8, následuje za znakem **kódování**, například `Windows-1250`. Podobně se zobrazí `LF` (Unix) nebo `CR` (starý Mac), pokud soubor nemá konce řádků systému Windows.

Při zapnutém zalamování se zobrazuje **vizuální** i **fyzická** pozice (měkké zalomení vs. skutečné řádky).

Pokročilé: pole znaku obsahuje kódy Unicode (mezinárodní znaková sada), řídicí znaky, náhradní páry a EOF (konec souboru).

## Editace

Popisky Zpět/Znovu popisují poslední akci (Psaní, Vložit, Nahradit vše, ...). Režim vložení/přepisování se přepíná klávesou **Insert** (Vložit). `F5` vloží datum/čas podle nastavení.

Chcete-li vybrat blok bez držení klávesy Shift, stiskněte `F8` (**Úpravy → Značka výběru**) tam, kde blok začíná, přejděte jakkoli na jeho konec, například šipkami, hledáním nebo příkazem Přejít na řádek, a stiskněte `F8` znovu. Text mezi oběma místy se vybere, v kterémkoli směru, a kurzor zůstane tam, kde jste. Značka není vidět: dokud je nastavená, ukazuje stavový řádek „Značka“. Výběr po druhém F8 čtečky obrazovky přečtou; první F8 je tiché, takže pokud si nejste jisti, zda je značka nastavená, podívejte se na stavový řádek.

- Značka zůstává u svého textu, i když upravujete, také při Nahradit vše, tabulkách automatických oprav a Zpět. Pokud se nahradí text kolem značky, například filtrem, značka se přesune na začátek nového textu; stejně tak při vrácení Nahradit vše nebo tabulky automatických oprav použitých před nastavením značky.
- Dalším stisknutím `F8` přímo na značce ji zrušíte. Zruší ji také otevření souboru nebo nový dokument.

Nové soubory se ukládají v kódování UTF‑8 bez značky BOM (značka pořadí bajtů) a s konci řádků systému Windows (CRLF, návrat vozíku + nový řádek). Existující soubor si ponechá kódování i konce řádků, se kterými byl otevřen, a to i u řádků, které přidáte. Pokud soubor obsahuje různé konce řádků, uloží se všechny jako ten nejčastější. RichEditor rozpozná UTF‑8 (se značkou BOM i bez ní) a UTF‑16 se značkou BOM; každý jiný soubor se čte v osmibitovém kódování vašeho systému Windows, v češtině tedy Windows‑1250. Soubor, který obsahuje jen písmena bez diakritiky, se považuje za UTF‑8.

Pokud napíšete znak, který kódování souboru neumí uložit, například emoji do souboru ve Windows‑1250, uložení se zeptá, zda soubor převést do UTF‑8. Dokud se nerozhodnete, automatické ukládání tohoto souboru je pozastaveno a jednou vás na to upozorní zpráva.

Soubor, který ve skutečnosti není textový, například obsahuje nulové bajty, se otevře pouze ke čtení a s upozorněním, protože by ho RichEditor nedokázal uložit celý. Režim pouze pro čtení u něj nelze vypnout. Nulové bajty se zobrazují jako symbol `␀`.

Při ukládání se nový text nejprve zapíše do dočasného souboru ve stejné složce a ten se pak vymění s původním souborem. Když je disk plný nebo se počítač během ukládání zastaví, původní soubor zůstane celý. Kde taková výměna není možná (například u souborů uvnitř WSL, symbolických a pevných odkazů), zapisuje se přímo do souboru: plný disk ani tak nic nepoškodí, ale přerušení v tu chvíli může soubor poškodit. Pokud vedle dokumentu najdete soubor s příponou `.tmp`, před kterou je v názvu `.~`, zůstal tam po přerušeném ukládání a může obsahovat nejnovější text.

Pokud se uložení nezdaří z důvodu odepřeného přístupu k chráněné cestě, editor nabídne opakování s oprávněními správce. Zobrazí se dialog UAC (řízení přístupu uživatelů); po potvrzení se soubor uloží prostřednictvím dočasné kopie. Platí pro Uložit (`Ctrl+S`) i Uložit jako.

Pokročilé: `SelectAfterPaste=1` automaticky vybere vložený text. Psaní pak vybranou část nahradí.

## Zalamování řádků a pozice

Zalamování mění pouze **zobrazení**, nikoli uložení souboru.

- **Zapnuto**: řádky se zalamují podle šířky okna.
- **Vypnuto**: dlouhé řádky zůstávají na jednom fyzickém řádku.

Poznámka: Při vypnutém zalamování může textová komponenta RichEdit ve verzi 8 a vyšší stále vizuálně dělit dlouhé řádky kolem ~1000 znaků bez vložení zalomení. Odpovídá to chování Windows 11 Poznámkového bloku a jde pouze o způsob zobrazení.

## Najít a nahradit

Najít a nahradit funguje jako v klasických editorech (`Ctrl+F`, `Ctrl+H`, `F3`, `Shift+F3`). Historie se ukládá pouze po provedení Najít/Nahradit/Nahradit vše.

Přejít na řádek (`Ctrl+G`) skočí na zadané číslo řádku a posune jej do zobrazení.
Počítání řádků se řídí nastavením zalamování: při zapnutém zalamování se počítají vizuální řádky, při vypnutém fyzické řádky.

Pokročilé:
- Escape sekvence (zástupné zápisy znaků): `\n`, `\r`, `\t`, `\\`, `\xNN`, `\uNNNN`. Neznámá sekvence `\X` vydá pouze znak `X` (zpětné lomítko je vypuštěno).
- Zástupné znaky v náhradě: `%0` vloží nalezený text, `%%` vloží znak `%`
- Nahradit vše lze plně vrátit zpět.

## Automatické ukládání a obnova relace

Automatické ukládání běží v intervalu (výchozí 1 minuta) a při přepnutí do jiné aplikace. Nepojmenované soubory se standardně neukládají automaticky.

Při vypnutí nebo restartu systému Windows RichEditor uloží neuloženou práci do souboru obnovení a při příštím spuštění jej načte. Obnovené soubory mají v titulku `[Obnoveno]`.

Pokud soubor obnovení při spuštění není dostupný (například pokud je editor přenosná aplikace naposledy používaná na jiném počítači nebo je soubor na odpojené jednotce), RichEditor zobrazí jeho úplnou cestu a zeptá se, zda to zkusit znovu při příštím spuštění. Odpovědí Ne ho přestane hledat; samotný soubor se nesmaže. Jakmile je umístění dostupné, lze soubor otevřít také ručně přes **Soubor → Otevřít soubor obnovení**.

Pokud byl soubor obnovení smazán a jeho složka stále existuje, už není co obnovit: RichEditor jednou zobrazí jeho úplnou cestu a přestane ho hledat.

**Soubor → Otevřít soubor obnovení** zobrazuje všechny soubory obnovení nalezené ve složce obnovy. Vybraný soubor se otevře se stejným stavem `[Obnoveno]` jako při automatické obnově — `Ctrl+S` otevře dialog Uložit jako, protože původní cesta není pro takto otevřené soubory známa. Položka **Smazat všechny soubory obnovení** v dolní části podnabídky trvale odstraní všechny soubory ze složky obnovy.

Pokročilé: `AutoSaveUntitledOnClose=1` uloží nepojmenovanou práci při zavření bez potvrzení.

## Znovu načíst

`Soubor -> Znovu načíst` (`Ctrl+R`) znovu načte aktuální soubor z disku a zahodí neuložené změny. Pokud existují neuložené změny, nejprve se zobrazí potvrzení. Kurzor se poté pokud možno vrátí na stejný řádek a sloupec, i když se obsah souboru změnil — RichEditor vyhledá okolní text poblíž původní pozice (a v případě potřeby kdekoli v dokumentu), místo aby se spoléhal na pouhý počet znaků, který by mohl nyní ukazovat jinam. Po dokončení se ve stavovém řádku krátce zobrazí zpráva `[Znovu načteno]`.

Znovu načíst je nedostupné pouze pro dokument, který nebyl nikdy uložen a nemá žádný snímek obnovy, ze kterého by bylo možné vycházet.

U dokumentu obnoveného z předchozí relace (`[Obnoveno]` v titulku) se Znovu načíst chová záměrně jinak: znovu načte přímo *snímek obnovy*, nikoli původní soubor na jeho uloženém místě. Tím se zahodí pouze úpravy provedené od obnovení, návratem do stavu, který RichEditor obnovil — původní soubor se nedotkne a dokument zůstane označen jako `[Obnoveno]`. Toto vždy vyžaduje potvrzení, i když dokument aktuálně nevykazuje žádné neuložené změny, protože automatické ukládání může uložit obsah obnoveného dokumentu na jeho původní místo a přitom záměrně ponechat stav obnovení aktivní — znovu načíst by v takovém stavu jinak mohlo tiše vrátit starší snímek. Pro načtení čisté verze původního souboru z doby před pádem použijte přímo `Soubor -> Otevřít` na dané cestě.

## Režim pouze pro čtení

Režim pouze pro čtení blokuje editaci, ale stále umožňuje prohlížení a navigaci. Lze otevírat soubory, Uložit jako, kopírovat a vybírat text, používat Najít a spouštět nedestruktivní filtry.

## Filtry (externí nástroje)

Filtry spouštějí externí příkazy nad výběrem (nebo aktuálním řádkem, pokud není výběr). Mohou vložit výstup, zobrazit jej, zkopírovat do schránky nebo běžet pouze pro vedlejší účinky. Tím se editor rozšiřuje bez nabalování vnitřních funkcí. Existují i interaktivní filtry (REPL, režim čti‑vyhodnoť‑vypiš) pro pokročilé použití, popsané v části o INI.

Příklady: Velká písmena, Malá písmena, Seřadit řádky, Počet řádků, Počet slov. Tyto příklady slouží jako základní ukázka; další možnosti jsou dostupné v nabídce.

Vestavěný filtr **Chytré pokračování** (dostupný přes `Ctrl+Enter`) přidá nový řádek pod aktuálním a inteligentně ho zahájí: neodrážkované seznamy (`-`, `+`, `*`) opakují stejnou odrážku; číslované seznamy (`1.` / `1)`) zvýší číslo; písmenkové seznamy (`a)` / `A)`) pokročí na další písmeno (s přenosem: `z`→`aa`, `Z`→`AA`); ostatní řádky zkopírují úvodní odsazení. Máte-li starší `RichEditor.ini` s původním filtrem Automatické odsazení v sekci `[Filter8]`, nahraďte v ní řádky `Command=`, `Name=` a popis novými hodnotami filtru Chytré pokračování.

Pokročilé: filtry a kategorie se definují v `RichEditor.ini`. Kategorie jsou plně uživatelské a lze je přejmenovat nebo vytvořit nové. Lze také nastavit, zda se filtr objeví v kontextové nabídce.

Pole `Command` přijímá předponu `script:` pro spuštění výrazu JScript přímo v procesu editoru (bez spouštění externího procesu). Speciální proměnná `INPUT` obsahuje vybraný text. Příklad: `script:INPUT.toLocaleUpperCase()`. Tento způsob správně zpracovává všechny znaky Unicode včetně diakritiky. Referenční dokumentace JScript: https://learn.microsoft.com/en-us/previous-versions//hbxc2t98(v=vs.85)

Při psaní výrazů `script:` je třeba mít na paměti tři věci:

- Hodnota za `script:` musí být jediný výraz — samostatné příkazy jako `var x = 1` na nejvyšší úrovni nejsou platné; pro víceřádkovou logiku použijte IIFE s návratovou hodnotou: `(function(){var n=INPUT.length;return String(n)})()`.
- Pokud se výraz vyhodnotí na `undefined`, `null` nebo prázdný řetězec, filtr tiše neprodukuje žádný výstup ani chybové hlášení — bezpečným zvykem je obalit výsledek do `String(…)`.
- Středník, před nímž je mezera nebo tabulátor kdekoliv v řádku `Command=`, je považován za začátek komentáře INI a vše za ním je tiše zahozeno — středníky proto pište bez předcházející mezery: `return x})()`, nikoli `return x })()`.

## Šablony

Šablony vkládají textové bloky s proměnnými. Můžete je vložit z `Nástroje -> Vložit šablonu` nebo pomocí výběru šablon (`Ctrl+Shift+T`).

Nabídka i výběr šablon obsahují šablony, které patří k typu aktuálního souboru, a jen tam fungují jejich klávesové zkratky. Pro občasnou výjimku, například tabulku Markdown v souboru SQL, slouží poslední položka `Všechny šablony` se šablonami všech typů souborů, seskupenými podle typu.

`Soubor -> Nový` vytvoří prázdný dokument zvoleného typu souboru, takže jsou hned k dispozici jeho šablony i přípona pro uložení.

### Typy souborů

Typ souboru má název a jednu nebo více přípon. Typ otevřeného dokumentu určuje, které šablony a klávesové zkratky se nabídnou, a každý typ se objeví v dialozích Otevřít a Uložit jako. Vestavěné jsou Markdown (`md`, `markdown`), Text (`txt`) a HTML (`html`, `htm`).

**Jak šablona najde svůj typ souboru.** Šablona neuvádí název svého typu. Klíčem `FileExtension` uvádí příponu a patří k tomu typu souboru, který tuto příponu má. Šablona bez `FileExtension` nepatří k žádnému typu a funguje v každém souboru.

Pokročilé: následující příklad v `RichEditor.ini` sleduje jednu šablonu až k dokumentům, ve kterých ji lze použít.

```ini
[Template1]
Name=Table
FileExtension=md
Template=| Sloupec | Sloupec |\n|---|---|\n| %cursor% | |
Shortcut=Ctrl+Shift+B

[FileType1]
Name=SQL
Extensions=sql,ddl
UseTemplatesFrom=Markdown
```

1. `FileExtension=md` přiřadí šablonu Table k vestavěnému typu Markdown, protože ten má příponu `md`. Šablona se proto nabízí v každém souboru `.md` i `.markdown`.
2. `[FileType1]` definuje nový typ SQL pro soubory `.sql` a `.ddl`.
3. `UseTemplatesFrom=Markdown` umožní souborům SQL používat i šablony Markdown. V souboru `.sql` se šablona Table nabízí v podnabídce Markdown a `Ctrl+Shift+B` ji vloží.
4. V jakémkoli jiném souboru, například `.txt`, je šablona Table jen ve `Všechny šablony` a `Ctrl+Shift+B` nedělá nic.

Klíče typu souboru:

- `Name` (povinný): název v nabídkách, v dialozích a v `UseTemplatesFrom`. Klíče jako `Name.cs` ho překládají.
- `Extensions`: seznam oddělený čárkami; první přípona se použije při uložení nového dokumentu tohoto typu.
- `UseTemplatesFrom` (volitelný): seznam dalších typů oddělený čárkami, jejichž šablony se nabídnou také, včetně jejich klávesových zkratek. Vlastní šablony typu k němu patří vždy.

Další pravidla:

- Pokud má stejnou klávesovou zkratku více šablon, má přednost šablona vlastního typu dokumentu, pak převzaté typy v uvedeném pořadí, nakonec šablony pro všechny soubory.
- Šablona smí používat `F8`. Tam, kam patří, ji F8 vloží a značku nastavíte příkazem **Úpravy → Značka výběru**; dokud je značka nastavená, F8 dokončí výběr. V ostatních dokumentech je F8 značka výběru.
- Definice s názvem vestavěného typu ho nahradí, například pro přidání přípon k typu Markdown.
- Přípona, kterou nemá žádný typ, funguje dál jako samostatný typ. Pokud mají všechny její šablony stejnou `Category`, stane se z ní název typu; jinak je názvem přípona, například `.rst`.
- `Category` jen seskupuje šablony uvnitř jejich typu. Kategorie, která jen opakuje název svého typu, se nezobrazuje.
- Chyby, například neznámý název v `UseTemplatesFrom` nebo přípona ve dvou typech, se vypíší do panelu výstupu.

### Proměnné šablon

Šablony podporují:

- `%cursor%` — pozice kurzoru po vložení
- `%selection%` — aktuální výběr
- `%clipboard%` — text ze schránky
- `%date%`, `%time%` — nastavitelné formáty
- `%shortdate%`, `%longdate%`, `%yearmonth%`, `%monthday%`
- `%shorttime%`, `%longtime%`

Pokročilé: šablony lze upravovat v `RichEditor.ini` (konfigurační soubor). Jména a popisy šablon lze lokalizovat pomocí klíčů `Name.xx` a `Description.xx` (například `Name.cs`). Neznámé proměnné zůstávají jako text.

## Doplňky (balíčky filtrů a šablon)

RichEditor lze rozšířit umístěním balíčků doplňků do složky `addons` vedle spustitelného souboru. Každý doplněk je podadresář obsahující `filters.ini`, `templates.ini` a/nebo `autocorrections.ini`.

Příklad rozložení:

```
RichEditor.exe
addons/
  my-tools/
    filters.ini
    tools/
      myfilter.exe
  snippets/
    templates.ini
  my-corrections/
    autocorrections.ini
```

- Soubory INI doplňků používají stejný formát sekcí `[Filter1]`/`[Template1]` jako hlavní `RichEditor.ini`. Klíč `Count=` je volitelný; pokud chybí, sekce se načítají postupně.
- Soubor `templates.ini` může také definovat typy souborů sekcemi `[FileType1]`. Typ definovaný v `RichEditor.ini` má přednost před stejnojmenným typem doplňku.
- Adresáře doplňků se načítají v abecedním pořadí podle názvu.
- Pokud doplněk definuje filtr nebo šablonu se stejným `Name=` jako existující položka, verze z doplňku ji přepíše (poslední načtený vyhrává). Přepsání se zaznamenává do panelu výstupu.
- Příkazy filtrů z doplňků se spouštějí s adresářem doplňku jako pracovním adresářem, takže relativní cesty k přibaleným nástrojům fungují.
- Pomocí `Nástroje -> Znovu načíst doplňky` lze znovu načíst všechny doplňky bez restartu.

## Tabulky automatických oprav

Tabulky automatických oprav definují dvojice hledaný text → náhrada, které lze aplikovat při psaní, na výstup REPLu nebo ručně přes nabídku.

**Ruční použití:** `Nástroje → Použít automatické opravy → _název tabulky_` aplikuje vybranou tabulku na aktuální výběr, nebo na celý dokument, není-li nic vybráno. Operace lze vrátit zpět. Podnabídka je zašedlá, pokud nejsou načteny žádné tabulky nebo je editor v režimu pouze pro čtení.

**Při psaní:** Tabulky označené `typing` v sekci `[AutocorrectionSettings]` se vyhodnocují po každém stisknutí klávesy. Znaky bezprostředně před kurzorem se porovnají se všemi záznamy (nejprve nejdelší hledaný řetězec); první shoda se nahradí jako jedna vrátitelná akce.

**Příznaky hledaného klíče:** Hledanému klíči lze předřadit `~` pro porovnávání bez rozlišení velikosti písmen, `<` pro shodu celých slov, nebo obojí (např. `~<barva`). Úvodní `\~` nebo `\<` se zpracuje jako doslovný znak.

**Umístění kurzoru (`\c`):** Kdekoli v náhradním řetězci lze zapsat `\c` a označit tak místo, kde má kurzor přistát po vložení náhrady. Vše vlevo od `\c` se vloží nalevo od kurzoru, vše vpravo napravo. Příklad: `(=(\c)` na vstup `(` vytvoří `()` s kurzorem uvnitř závorek.

**Pozor — `[` a `<` na začátku hledaného klíče je nutné escapovat.** Řádek začínající `[` je interpretován jako záhlaví sekce INI a tiše ukončí tabulku — všechny záznamy za ním jsou ztraceny. Úvodní `<` je brán jako příznak shody celého slova. Oba znaky je nutné escapovat zpětným lomítkem: `\[=[\c]` a `\<=<h1>\c</h1>`. Znak `(` escapování nevyžaduje, což může budit falešný pocit bezpečí, než přidáte záznam s `[`.

**Pomocníci pro páry znaků:** Pokud náhradní řetězec obsahuje `\c` a uzavírací část je jediný znak, automaticky se aktivují dva pomocníci (řízeni klíčem `SmartPairAssist=1` v sekci `[Settings]`, výchozí hodnota):
- Napsání uzavíracího znaku, pokud je kurzor bezprostředně před ním, znak přeskočí místo vložení duplicitního.
- Stisk Backspace ihned po vložení páru smaže oba znaky najednou.

`SmartPairAssist=0` oba pomocníky vypíná, přičemž umístění kurzoru pomocí `\c` zůstává funkční.

**Zvukový signál:** Po každé automatické opravě při psaní lze volitelně přehrát soubor WAV. Nastavte klíč `AutocorrectionSound=<cesta>` v sekci `[Settings]` – relativní cesty se hledají od složky s `RichEditor.exe`. Výchozí hodnotou je prázdný řetězec, který zvuk vypíná.

**Výstup REPLu:** Tabulky označené `repl` se aplikují na každý přijatý blok textu od REPLu, ještě před odstraněním ANSI barevných kódů.

Tabulky se definují v souborech `autocorrections.ini` uvnitř balíčků doplňků nebo přímo v `RichEditor.ini`. Aktivace se řídí sekcí `[AutocorrectionSettings]` v hlavním `RichEditor.ini` (nikdy v souborech doplňků). Viz `docs/autocorrection_tables.md` pro úplný popis formátu INI.

## Adresy URL

Adresy URL (webové odkazy) se detekují automaticky. Enter na adresu URL ji otevře, pravým tlačítkem lze adresu URL otevřít nebo zkopírovat. Pokud je pohyb kurzoru pomalý ve velmi velkém souboru, nastavte `DetectURLs=0` v sekci `[Settings]` a restartujte editor.

## Konfigurace (INI – konfigurační soubor)

Při prvním spuštění se vytvoří `RichEditor.ini` (konfigurační soubor INI) vedle souboru exe (spustitelný soubor programu). Soubor je samopopisný díky komentářům a je bezpečné jej upravovat, pokud je aplikace zavřená. Řádky začínající `;` nebo `#` se berou jako komentáře. Pokud komentáře odstraníte a chcete je zpět, stačí INI smazat a nechat aplikaci znovu vytvořit.

Níže je kompletní, strukturovaný přehled všech sekcí a klíčů, které editor používá. Uvedené výchozí hodnoty odpovídají automaticky vytvořenému INI.

### [Settings]

Chování editoru a výchozí volby.

- `WordWrap` (výchozí `1`): 1 = zapnuto, 0 = vypnuto; určuje, zda se dlouhé řádky zalamují podle šířky okna.
- `AutosaveEnabled` (výchozí `1`): hlavní přepínač automatického ukládání.
- `AutosaveIntervalMinutes` (výchozí `1`): interval automatického ukládání; 0 vypne časovač, i když je automatické ukládání zapnuté.
- `AutosaveOnFocusLoss` (výchozí `1`): automatické ukládání při přepnutí do jiné aplikace.
- `ShowMenuDescriptions` (výchozí `1`): popisy filtrů v nabídce (přístupnost).
- `SelectAfterPaste` (výchozí `0`): automaticky vybere vložený text.
- `AutoSaveUntitledOnClose` (výchozí `0`): uloží nepojmenované soubory při zavření bez dotazu.
- `AutoSaveTempDir` (výchozí prázdné): vlastní složka pro soubory obnovení a pomocné soubory při ukládání se zvýšenými právy. Ponechte prázdné pro použití `%TEMP%\RichEditor\`. Zadejte absolutní cestu (proměnné prostředí se nevyhodnocují). Užitečné při spouštění RichEditoru jako přenosné aplikace — nastavte cestu ve stejné složce jako exe, aby soubory obnovení cestovaly s editorem.
- `DetectURLs` (výchozí `1`): 1 = detekuje a zvýrazňuje adresy URL (modrý podtržený text, otevření kliknutím nebo Enter, odečítač obrazovky oznámí jako odkaz). Nastavte na 0, pokud je pohyb kurzoru pomalý v velmi velkých souborech – RichEdit prohledává dokument při každém stisku klávesy, je-li detekce URL zapnutá. Vyžaduje restart. Stavový řádek zobrazí „URL: vypnuto" při zakázání.
- `TabSize` (výchozí `8`): šířka tabulátoru v počtu mezer (1–32).
- `SelectAfterFind` (výchozí `1`): nechá nalezený text vybraný.
- `FindMatchCase` (výchozí `0`): výchozí hledání rozlišuje velikost písmen.
- `FindWholeWord` (výchozí `0`): výchozí hledání pouze celých slov.
- `FindUseEscapes` (výchozí `0`): povolí escape sekvence (\n, \t, \xNN, \uNNNN) v Najít/Nahradit. Neznámá sekvence `\X` vydá pouze `X` (zpětné lomítko je vypuštěno).

Formát data a času.

- `DateTimeTemplate` (výchozí `%date% %time%`): vkládá `F5` a příkaz Čas a datum. Použijte `%date%`/`%time%` pro respektování `DateFormat`/`TimeFormat`, nebo použijte `%shortdate%`, `%longdate%`, `%shorttime%`, `%longtime%` přímo.
- `DateFormat` (výchozí `%shortdate%`): formát pro `%date%` v šablonách. Nastavte na vestavěnou proměnnou (např. `%shortdate%`) nebo vlastní formátovací řetězec.
- `TimeFormat` (výchozí `HH:mm`): formát pro `%time%` v šablonách. Nastavte na vestavěnou proměnnou (např. `%shorttime%`) nebo vlastní formátovací řetězec.
- `OutputPaneLines` (výchozí `5`): výška panelu výstupu. Celé číslo udává pevný počet řádků (např. `10`); hodnota s `%` udává procento dostupné plochy (např. `20%`).
- `OutputPaneReadOnly` (výchozí `0`): `1` = panel výstupu je jen pro čtení; `0` = panel je editovatelný.
- `FilterDebug` (výchozí `0`): `1` zapne ladící výpis pro spouštění filtrů a REPL. Při aktivaci panel výstupu zobrazuje vyřešený příkaz, pracovní adresář, návratový kód a stderr pro každé spuštění filtru. U relací REPL se navíc zaznamenává každý odeslaný vstupní řádek a přijatý výstup. V režimu REPL lze zadat `\raw:<text>` na řádku s výzvou a text se odešle s rozšířením escape sekvencí bez automatického konce řádku — užitečné pro testování přesných sekvencí bajtů. Tento klíč se ve výchozím stavu do INI nezapisuje; přidejte `FilterDebug=1` ručně, když je potřeba pro odstraňování problémů.

Proměnné data/času a vlastní formáty (formátovací značky systému Windows).

- Vestavěné proměnné:
  - `%shortdate%`: krátké datum systému (např. 20. 1. 2026).
  - `%longdate%`: dlouhé datum systému (např. pondělí 20. ledna 2026).
  - `%yearmonth%`: rok a měsíc (např. leden 2026).
  - `%monthday%`: měsíc a den (např. 20. ledna).
  - `%shorttime%`: krátký čas bez sekund (např. 22:30).
  - `%longtime%`: dlouhý čas se sekundami (např. 22:30:45).
- Značky pro datum: `d dd ddd dddd M MM MMM MMMM y yy yyyy g gg`.
- Značky pro čas: `h hh H HH m mm s ss t tt`.
- Příklady šablon: `DateTimeTemplate=%date% 'v' %time%`, `DateTimeTemplate=%longdate% 'v' %shorttime%`.
- Vlastní formáty data (příklady): `yyyy-MM-dd`, `dd.MM.yyyy`, `MMMM d, yyyy`.
- Vlastní formáty času (příklady): `HH:mm`, `h:mm tt`, `HH:mm:ss`.
- Literály: uzavřete do jednoduchých uvozovek (příklad: `DateTimeTemplate=%longdate% 'v' %shorttime%`).

Volba knihovny RichEdit (pokročilé).

RichEdit je textová komponenta editoru; v případě potřeby lze použít jinou nebo novější knihovnu.

- `RichEditLibraryPath` (výchozí prázdné): cesta k vlastní knihovně RichEdit (DLL, dynamická knihovna); prázdné = automatická volba.
- `RichEditClassName` (výchozí prázdné): volitelné přepsání třídy okna (např. `RichEditD2DPT`, `RichEdit60W`).
- `AutocorrectionSound` (výchozí prázdné): soubor WAV přehrávaný po každé automatické opravě při psaní; relativní cesty se hledají od složky s `RichEditor.exe`. Prázdná hodnota zvuk vypíná.
- `SmartPairAssist` (výchozí `1`): `1` zapne přeskočení uzavíracího znaku a mazání páru klávesou Backspace pro automatické opravy při psaní, které používají `\c` s jediným uzavíracím znakem. Hodnota `0` oba pomocníky vypíná; umístění kurzoru pomocí `\c` zůstává funkční.

Interní stav (běžně se neupravuje ručně).

- `CurrentFilter` (výchozí prázdné): naposledy vybraný filtr podle názvu.
- `CurrentREPLFilter` (výchozí prázdné): naposledy vybraný interaktivní filtr (REPL) podle názvu.

### [Filters] a [FilterN]

`[Filters]` má volitelný klíč:

- `Count` (volitelný): počet filtrů. Pokud chybí, sekce filtrů se načítají postupně (`[Filter1]`, `[Filter2]`, ...) dokud se nenarazí na prázdný nebo chybějící `Name=`.

Každý `[FilterN]` definuje jeden filtr. Povinné položky:

- `Name`: zobrazený název.
- `Command`: příkaz k provedení.

Běžné volitelné položky:

- `Description`: krátký popis (zobrazuje se v nabídce, pokud je zapnuto).
- `Category`: skupina v podnabídce (libovolný název).
- `Name.xx` / `Description.xx`: lokalizace (např. `Name.cs`).
- `Action` (výchozí `insert`): typ chování. `insert` = vložit výstup, `display` = zobrazit výstup, `clipboard` = uložit do schránky, `none` = pouze vedlejší účinek, `repl` = interaktivní režim (REPL).

Klíče specifické pro akci:

- `Insert` (výchozí `below`): `replace` (nahradit), `below` (vložit pod řádek) nebo `append` (připojit na konec).
- `Display` (výchozí `messagebox`): `messagebox` (dialogové okno), `statusbar` (stavový řádek) nebo `pane` (panel výstupu).
  - `pane` zobrazí výstup v panelu výstupu pod editorem. Panel se objeví při prvním použití a zůstane viditelný po celou dobu běhu aplikace.
  - Volitelný klíč `Pane` (hodnoty oddělené čárkou): `append` (připojit k existujícímu obsahu místo nahrazení), `focus` (přesunout fokus na panel po zápisu), `start` (umístit kurzor na začátek nově zapsaného výstupu: pozice 0 při nahrazení, začátek připojeného bloku při připojení). Příklad: `Pane=append,focus`.
- `Clipboard` (výchozí `copy`): `copy` (zkopírovat) nebo `append` (připojit k již zkopírovanému).
- `PromptEnd` (výchozí `> `): ukončení REPL výzvy (např. `> ` nebo `$ `).
- `EOLDetection` (výchozí `auto`): rozpoznání konce řádku (EOL, konec řádku) ve výstupu REPL. `auto` se řídí prvním výstupem; `crlf` = Windows, `lf` = Unix/Linux (např. Linux a WSL – Subsystém Windows pro Linux), `cr` = klasický Mac.
- `ExitNotification` (výchozí `1`): 1 zobrazí dialog po ukončení REPL filtru, 0 bez hlášení.

Kontextová nabídka:

- `ContextMenu` (výchozí `0`): zobrazit v kontextové nabídce (1) nebo pouze v nabídce Nástroje (0).
- `ContextMenuOrder` (výchozí `999`): pořadí v kontextové nabídce; nižší číslo = výše.

### [Templates] a [TemplateN]

`[Templates]` má volitelný klíč:

- `Count` (volitelný): počet šablon. Pokud chybí, sekce šablon se načítají postupně dokud se nenarazí na prázdný nebo chybějící `Name=`.

Každý `[TemplateN]` definuje jednu šablonu:

- `Name`: název šablony.
- `Description`: krátký popis.
- `Category`: volitelná skupina uvnitř typu souboru šablony (libovolný název).
- `Name.xx` / `Description.xx`: lokalizace (např. `Name.cs`).
- `FileExtension` (výchozí prázdné): přípona bez tečky typu souboru, ke kterému šablona patří; prázdné = každý soubor. Viz „Typy souborů“.
- `Template`: text šablony; podporuje `\n`, `\t`, `\r`, `\\`.
- `Shortcut` (výchozí prázdné): volitelná klávesová zkratka. Použijte formát jako `Ctrl+1`, `Ctrl+Shift+C` nebo `Alt+F2`. Názvy kláves se zapisují anglicky. Podporované názvy kláves: písmena A–Z, čísla 0–9, F1–F12 a klávesy jako `Enter` (potvrzení), `Space` (mezerník), `Tab` (tabulátor), `Backspace` (zpětné mazání), `Delete` (smazat), `Insert` (vložit), `Home` (začátek), `End` (konec), `PageUp`/`PageDown` (o stránku) a šipky. Zkratky v konfliktu s vestavěnými příkazy jsou ignorovány; pokud si nejste jistí názvy kláves, podívejte se na ukázky v `RichEditor.ini`.

### [FileTypeN]

Každý `[FileTypeN]` definuje jeden typ souboru; sekce se čtou od `[FileType1]`, dokud nechybí `Name=`. Mohou být i v souboru `templates.ini` doplňku.

- `Name` (povinný): název v nabídkách, dialozích a v `UseTemplatesFrom`; `Name.xx` ho překládá.
- `Extensions`: seznam přípon bez tečky oddělený čárkami; první se použije při ukládání.
- `UseTemplatesFrom` (volitelný): seznam dalších typů oddělený čárkami, jejichž šablony a zkratky se nabídnou také.

Příklad viz „Typy souborů“.

### [MRU]

MRU je seznam naposledy použitých souborů. `File1` je nejnovější položka, poté `File2`, `File3` atd. Délka seznamu závisí na použití.

### [AutocorrectionSettings]

Určuje, které tabulky automatických oprav se aplikují automaticky. Každý klíč je název tabulky (odpovídající `Name=` v příslušné sekci `[AutocorrectionTableN]`); hodnotou je čárkami oddělený seznam režimů:

- `typing` – aplikovat po každém stisknutí klávesy.
- `repl` – aplikovat na příchozí výstup REPLu před odstraněním ANSI barev.

Příklad:

```ini
[AutocorrectionSettings]
Emoticons=typing,repl
Abbrev=typing
```

Tabulky, které zde nejsou uvedeny, jsou dostupné pouze pro ruční použití přes podnabídku `Nástroje → Použít automatické opravy`.

### [FindHistory] / [ReplaceHistory]

Každá sekce obsahuje:

- `Count`: počet položek historie.
- `Item1`, `Item2`, ...: nejnovější položka je vždy `Item1`.

### [Resume]

Data obnovy:

- `ResumeFile`: cesta k aktuálnímu souboru obnovení (nastavuje se za běhu; maže se po úspěšném načtení).
- `OriginalPath`: původní cesta (prázdné pro nepojmenované soubory).
- `Encoding`: číslo kódové stránky původního souboru; samotný soubor obnovení je vždy v UTF‑8.

Soubory obnovení jsou standardně v `%TEMP%\RichEditor\`, nebo ve složce nastavené pomocí `AutoSaveTempDir`.

## Podpora čteček obrazovky

RichEditor opatřuje ovládací prvky přístupnými názvy pomocí MSAA Dynamic Annotation API (`IAccPropServices`). NVDA, JAWS a Předčítání Windows oznamují:

- **„Textový editor"** pro hlavní editační oblast.
- **„Panel výstupu"** pro sekundární panel výstupu (je-li zobrazený).

Tyto názvy přebírají klienti MSAA i UI Automation jako vlastnost Name daného ovládacího prvku.

## RichEdit knihovna (pokročilé)

RichEditor umí načítat novější knihovny RichEdit (DLL) pro lepší přístupnost a vykreslování. Windows 11 Poznámkový blok používá moderní RichEdit s lepším chováním kurzoru a výběru v prostém textu (zejména u konců řádků a koncových mezer) a s podporou DirectWrite a UI Automation pro barevná emoji a čtečky obrazovky.

Můžete použít knihovnu RichEdit ze sady Microsoft Office (např. Office 2013+), která často obsahuje novější opravy než systémová knihovna. K tomu slouží `RichEditLibraryPath` a `RichEditClassName` v INI. Pro Windows Poznámkový blok může cesta vypadat například takto: `C:\Program Files\WindowsApps\Microsoft.WindowsNotepad_11.x.x.x_x64__8wekyb3d8bbwe\Notepad\riched20.dll`.

## Příkazová řádka (pokročilé)

```
RichEditor.exe [volby] [soubor]

/nomru     Otevřít bez přidání do MRU (seznam nedávných souborů)
/readonly  Otevřít v režimu pouze pro čtení
```

Poznámka: `/elevated-save` je interní přepínač, který editor používá při opakování uložení s oprávněními správce. Není určen pro přímé použití.

## Klávesové zkratky

Názvy kláves jsou uvedeny podle popisků na klávesnici (Ctrl, Shift, Alt, Enter apod.).

### Zkratky aplikace

| Zkratka | Akce |
| --- | --- |
| Ctrl+N | Nový |
| Ctrl+O | Otevřít |
| Ctrl+L | Otevřít umístění (zadat cestu k souboru nebo složce) |
| Ctrl+R | Znovu načíst aktuální soubor z disku |
| Ctrl+S | Uložit |
| Ctrl+Z | Zpět |
| Ctrl+Y | Znovu |
| Ctrl+X | Vyjmout |
| Ctrl+C | Kopírovat |
| Ctrl+V | Vložit |
| Ctrl+A | Vybrat vše |
| Ctrl+W | Zalamování řádků |
| F3 | Najít další |
| Shift+F3 | Najít předchozí |
| Ctrl+F | Najít |
| Ctrl+H | Nahradit |
| Ctrl+G | Přejít na řádek |
| Ctrl+F2 | Přepnout záložku |
| F2 | Další záložka |
| Shift+F2 | Předchozí záložka |
| F5 | Čas a datum |
| F8 | Značka výběru: nastavit, pak vybrat od ní |
| Ctrl+Enter | Spustit filtr |
| Ctrl+Shift+T | Výběr šablon |
| Ctrl+Shift+I | Spustit interaktivní režim |
| Ctrl+Shift+Q | Ukončit interaktivní režim |
| F6 | Přepnout fokus mezi editorem a panelem výstupu (pokud je panel viditelný) |
| Ctrl+Shift+Delete | Vymazat panel výstupu (pokud je fokus v panelu) |

### Zkratky RichEdit

Tyto zkratky poskytuje samotný RichEdit (editovací komponenta):

| Zkratka | Akce |
| --- | --- |
| Alt+X | Převod Unicode hex na znak (a zpět) |
| Alt+Shift+X | Převod znaku na Unicode hex |
| Ctrl+Left/Right | Pohyb o slovo |
| Ctrl+Up/Down | Pohyb po odstavcích |
| Ctrl+Home/End | Začátek/konec dokumentu |
| Ctrl+Page Up/Down | Pohyb o stránku |
| Shift+Arrow | Rozšířit výběr |
| Ctrl+Shift+Arrow | Rozšířit výběr o slovo/odstavec |
| Ctrl+Backspace | Smazat předchozí slovo |
| Ctrl+Delete | Smazat další slovo |
| Shift+Delete | Vyjmout |
| Shift+Insert | Vložit |
| Insert | Přepnout přepisování |
