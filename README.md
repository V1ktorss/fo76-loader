# FO76Loader (Prototyp)

F4SE-Plugin für **Fallout 4 1.11.240**: Das Spiel liest originale Fallout-76-Dateien
direkt. Das Plugin übersetzt sie beim Laden im Speicher. Einzige Ausnahme: Glanzkarten werden
beim ersten Gebrauch einmal erzeugt und unter `Data/textures/fo76loader` behalten. Der Ordner
darf jederzeit gelöscht werden, zum Beispiel nachdem sich Texturen geändert haben.

**Ziel:** Alles außer ESP/ESM und Skripten soll im Original ladbar sein, also Modelle, Skelette, Materialien, Texturen,
Animationen und Audio.

## Stand

| Dateityp | Stand |
|---|---|
| Statische Modelle (NIF, Stream 155) | übersetzt |
| Kollision (Gitter, konvexe Körper, Kapseln, Verbünde; fest, animiert, beweglich) | übersetzt, im Spiel an zwei Objekten bestätigt (siehe Spieltest 3) |
| Kollision mit Gelenken, Ragdolls, Skelette (ab 0.5.0) | übersetzt, außerhalb des Spiels geprüft; Verbrannten-Skelett lädt im Spiel, Ragdoll dort noch nicht bestätigt |
| Audio (`.xwm`, `.wav`, `.fuz`) | Stichprobe hat dasselbe Format wie Fallout 4, keine Übersetzung nötig; welche Figur was sagt, steht im Plugin (ESP) |
| Materialien (BGSM 17 bis 22) | übersetzt |
| Texturen `_d`, `_n` | werden unverändert an das Spiel gereicht |
| Texturen `_r`, `_l` | werden zu einer `_s`-Karte (höchstens 1024 Pixel) umgerechnet, lose oder aus Texturarchiven, im Spiel an zwei losen Texturen bestätigt; ein vorhandenes `_s` geht vor. BC7 noch nicht |
| Figuren- und Kleidungsmodelle | übersetzt, siehe unten |
| Animationen, Skelette und Verhaltensgraphen (`.hkx`, ab 0.6.0) | übersetzt, außerhalb des Spiels geprüft, im Spiel mit dem Opossum getestet (3.12.2026); Laufmischung ab 0.7.0, im Spiel noch nicht getestet |
| `Meshes/AnimTextData` (ab 0.6.0) | übersetzt, außerhalb des Spiels geprüft, im Spiel mit dem Opossum getestet (3.12.2026) |
| Effektmaterialien (BGEM), Partikel, Stoffphysik | noch nicht |
| Plugin-Daten (ESM) und Skripte | nicht Teil dieses Plugins |

**Spieltest 1 (3.12.2026): Absturz beim Start.** Das Plugin spulte normale Modelle aus
komprimierten Archiven zurück, was die Engine nicht unterstützt; sie verloren so ihren
Dateianfang. Behoben durch `core/ReplayStream.h`. 
**Spieltest 2 (3.12.2026): erfolgreich.** Ein originales Fallout-76-Modell (Opossum) mit originalem
Material wurde als lose Datei geladen und angezeigt. Getestet ist damit genau ein Objekt.
**Spieltest 3 (3.12.2026, Version 0.2.0): erfolgreich.** Opossum (Gitter, fest) und Vase (Verbund, beweglich)
wurden laut Log geladen, kein Absturzbericht; der Nutzer bestätigt die Kollision. Kapseln, einzelne
konvexe Körper und animierte Objekte sind im Spiel noch nicht getestet.
**Spieltest 4 (3.12.2026, Version 0.3.0): erfolgreich.** Zwei Glanzkarten wurden erzeugt und von der Engine
gefunden, kein Absturzbericht; der Nutzer bestätigt den Glanz. Offen: Texturen aus BA2-Archiven im
Spiel. Die Karten brauchten im Spiel rund 0,3 s.
**Version 0.3.1:** Ursache war ein Build ohne Compiler-Optimierung. Das Windows-Programm braucht unter Wine
jetzt rund 30 ms je Karte (1024 Pixel) statt rund 280 ms, mit demselben Ergebnis. 
**Spieltest 5 (3.12.2026, Version 0.3.1): läuft**, kein Absturzbericht. Beide Glanzkarten wurden wiederverwendet
(rund 2 ms; das erste Material braucht einmalig rund 90 ms, vermutlich für das Einlesen der Archivlisten). Die Zeit zum
Erzeugen ist im Spiel deshalb noch nicht nachgemessen.

 Getestet ist der Übersetzer-Kern außerhalb des Spiels:
1.532 originale Modelle und 11 Materialien, davon 1.495 übersetzt und 48 mit Begründung
abgelehnt; dazu 3.000 absichtlich beschädigte Dateien ohne Absturz.

Kollision (Version 0.2.0): Bei allen 1.484 übersetzten Modellen ist die komplette Kollision
übernommen, Feld für Feld gegen die Originale geprüft (`test/check_havok.py`). Die Regeln
stammen aus rund 10.900 originalen Fallout-4-Kollisionen. 17.040 beschädigte Varianten
liefen ohne Absturz (`test/fuzz_havok.cpp`). Weggelassen werden Daten, die Fallout 4 nicht
kennt oder nirgends benutzt: Kantenglättung der Gitter und Nachbarschaft konvexer Körper.
Offen: Materialkennungen und Kollisionsebenen werden unverändert übernommen; kennt Fallout 4
eine Kennung nicht, können Schritt- und Einschlageffekte fehlen.

Glanz (Version 0.3.0): Die Regel stammt aus 250 Texturen, die es in beiden Spielen gibt: Glanz ist der
Rotkanal von `_l`; die Stärke ist das Größere aus 0,7 x Glanz und `_r`. Gegen die echten
Fallout-4-Karten ist der mittlere Fehler der Stärke 0,14 (nur `_r`: 0,23). 300 erzeugte Karten
wurden mit einem zweiten Decoder geprüft, 6.000 beschädigte Eingaben liefen ohne Absturz.
Außerdem wurden 27.884 von 27.910 Materialien des SeventySix-Archivs übersetzt, die übrigen 26 sind
schon im Fallout-4-Format. Metalle können zu dunkel wirken: Ihre Farbe steckt in Fallout 76
teils in `_r`, die Farbtextur bleibt aber unverändert.

## Testen

1. `dist/FO76Loader Test` als Mod im Mod-Manager installieren.
2. Im Spiel einen sauberen Teddybären ansehen. Er müsste jetzt ein ausgestopftes Opossum sein.
   Die Texturen liegen dem Testmod bei.
   Es ist fest: Man kann nicht hindurchlaufen, Schüsse treffen es.
   Ein schmutziger Teddybär müsste eine Vase sein, die umfällt und sich schieben lässt.
3. Log: `Dokumente/My Games/Fallout4/F4SE/FO76Loader.log`

## Aufbau

- `core/`: Übersetzer, reines C++ ohne Spielabhängigkeit
- `src/main.cpp`: die Einstiegspunkte in der Engine (Modelle, Materialien, hkx, AnimTextData)
- `test/`: Prüfprogramme für den Kern
- `lib`, `toolchains`, `xmake-repo`: Verknüpfungen zu `FO76Variants/plugin`

Bauen:

    xmake f -p windows -a x64 -m release -y && xmake -y

`dist/` enthält Spieldateien aus Fallout 76 und gehört nicht auf GitHub.

## Testwelt

`dist/FO76Loader Testwelt/` enthält Spieldateien und ist nicht zum Hochladen. `FO76LoaderTest.esp` hat die Welt
`FO76TestWelt` (49 flache Zellen) mit 13 FO76-Modellen unter `meshes/fo76test/`. Bewegliche Objekte sind Bootsmotor
und Ruder. Zum Vergleich stehen eine Straße und ein Auto aus Fallout 4 daneben. Die DLL kommt aus
`FO76Loader Test`. Aufruf in der Konsole: `cow FO76TestWelt 0 0`.
Dateien, die Fallout 4 unter demselben Pfad schon hat, sind nicht enthalten. Straße, Gehweg, Leitplanke und
Teile des Lasters benutzen deshalb Materialien aus Fallout 4.
Erster Spieltest der Testwelt (2026-12-03): nur die beiden Vergleichsobjekte aus Fallout 4 erschienen, kein FO76-Modell
wurde angefordert. In der ESP stand `WRLD` vor `STAT`/`MSTT`. Neu gebaut mit den Objekten zuerst, Spieltest offen.
Zweiter Spieltest (2026-12-03): bestanden. Die Objekte sind da (vom Nutzer bestätigt), laut Log 13 von 13 Modellen und
12 von 12 Materialien geladen, ohne Warnung und ohne Absturz. Die Reihenfolge der ESP-Gruppen war der Fehler.
Glanztexturen entstanden im Spiel in rund 30 bis 45 ms je Stück, die erste in rund 100 ms.
Vom Nutzer im Spiel bestätigt: Einschüsse, Kollision und das Anstoßen von Motor und Ruder passen.

## Skelettmodelle (0.4.0)

Im Spiel geladen: Körper, Hände, Kopf und Outfit des Verbrannten (aus BACUP zurückgebaut, kein Original). Offen: Nach einem
Kopfschuss zieht sich der Hals in die Länge. Neue Tests nur noch mit Dateien aus der offiziellen Steam-Installation.

Figuren- und Kleidungsmodelle (`BSSkin::Instance`, `BSSkin::BoneData`, `BSSubIndexTriShape`) werden übersetzt.

- Geprüft mit `test/check_skin.py`: 2.002 Fallout-4-Modelle und 1.033 von BACUP konvertierte Modelle, beide künstlich
  auf Stream 155 gebracht, dazu 36 echte 155er-LOD-Modelle. Knochen, Gewichte und Segmente sind danach gleich.
- `test/fuzz_skin.cpp`: 79.500 beschädigte Eingaben ohne Absturz.
- Ein originales Fallout-76-Figurenmodell lag zum Testen nicht vor.
- Nicht unterstützt: Stoffphysik (wird weggelassen), Shadertypen für
  Haut-, Gesichts- und Haarfarbe.

### Originale Skelettmodelle (offizielle Steam-Installation)

4.107 originale Modelle mit Skelett aus `actors`, `clothes` und `armor`: ab 0.5.0 werden 3.724 übersetzt (0.4.0: 2.970),
383 abgelehnt. Gründe vor allem `BSBehaviorGraphExtraData` (144), `BSEffectShaderProperty` (130) und `NiControllerManager` (56).

### Skelette und Ragdolls (0.5.0)

Grund für den Kieferfehler und vermutlich auch für den langgezogenen Hals: Das Skelett der Verbrannten hat einen Knochen
`jaw`, das Fallout-4-Menschenskelett nicht. Punkte an diesem Knochen blieben stehen. Der Loader übersetzt deshalb jetzt
das Originalskelett: `bhkRagdollSystem`, die Gelenkarten `hkpRagdollConstraintData` und `hkpLimitedHingeConstraintData`,
Motoren, Kugelformen, `NiTransformController` und einfache Zusatzdaten. Scheitert die Ragdoll, wird das Skelett abgelehnt.

- Gegenprobe: Alle Gelenke der übersetzten Ragdoll sind wertgleich (Toleranz 0,001) mit dem Fallout-4-Menschenskelett.
- `test/check_havok.py`: keine Abweichung in allen 3.724 übersetzten Modellen. 48.240 beschädigte Eingaben ohne Absturz.
- Spieltest (3.12.2026): Das Skelett lädt laut Log, der Nutzer bestätigt den Mund. Ragdoll und Hals nach dem Tod sind noch offen.
- Der Kiefer bewegt sich nicht von selbst: Die Fallout-4-Animationen kennen den Knochen nicht. Er folgt dem Kopf.

### Testpaket Verbrannte (`dist/FO76Loader Verbrannte`)

Enthält Spieldateien, nicht hochladen. Modelle, SSF, Materialien und Texturen stammen unverändert aus den offiziellen
Archiven. Eigene Rasse ohne Menschenkopf, der Körper ist Haut und keine Kleidung. `cow FO76ScorchedWelt 0 0`
führt zu drei Verbrannten (Mann, Frau, Minenarbeiter). Das Skelett ist
das Original, die Animationen sind die von Fallout 4. Eigene, noch stumme Stimmtypen `FO76CrScorchedMale/Female` ersetzen
die Synth-Stimme der Vorlage.

## Animationen (0.6.0)

Fallout 76 speichert `.hkx` als Havok-2015-Tagfile, Fallout 4 liest Havok-2014-Packfiles. Der Loader übersetzt beim Laden
(`core/Hkx.cpp`; die Klassen von Fallout 4 stehen in `core/HavokClasses.inc`, erzeugt von `test/make_classes.py`).

- Alle 24.201 hkx-Dateien der offiziellen Installation: ab 0.7.0 24.188 übersetzt (0.6.0: 24.152), Feld für Feld gegen das
  Original geprüft (`test/check_hkx.py`), keine Abweichung. 13 werden mit Begründung im Log abgelehnt.
- 1.157 Dateien, die es in beiden Spielen gibt, wurden mit den Originalen von Fallout 4 verglichen. Daraus stammen drei Regeln:
  Verweise auf andere Verhaltensgraphen brauchen in Fallout 4 die Endung `.hkx` (Fallout 76 lässt sie weg, ohne sie findet
  Fallout 4 den Graphen nicht), Clips ohne Animationsnamen bekommen einen leeren Namen, Ragdoll-Körper behalten ihre Namen.
- Schadenstests (`test/fuzz_hkx.cpp`, `test/fuzz_havok.cpp`) ohne Fund.

Abgelehnt werden:

| Grund | Dateien |
|---|---|
| Gelenkarten `hkpHinge-`, `hkpFixed-`, `hkpBallAndSocket-`, `hknpBreakableConstraintData` | 7 |
| `hkaDirectionalReferenceFrame` (vier Animationen des Radfasans) | 4 |
| `hkMemoryResourceHandle`, `hkbHoldFromBlendingTransitionEffect` | je 1 |

Weggelassen und im Log vermerkt werden Stoffphysik, `BSAssignBoneWeightsModifier` und weitere Blickziel-Sätze.

### Laufmischung (0.7.0)

`BSLocomotionBlendGenerator` gibt es nur in Fallout 76 (36 Graphen, 133 Knoten: Menschen, Verbrannte, Supermutanten,
Maulwurfsmenschen, Hunde, Powerrüstung, Radtruthahn, Jersey Devil, Pionier, Alien). Er hält je eine Mischung für Gehen,
Joggen und Rennen mit Animationen für mehrere Richtungen und gewichtet sie zur Laufzeit selbst. Der Code dafür ist in
`Fallout76.exe` verschlüsselt und konnte nicht gelesen werden. Der Loader baut dasselbe aus gewöhnlichen Fallout-4-Knoten:

- Der Knoten wird eine Mischung über `Speed` (parametrisch, synchron). Ihre Kinder sind die Geh-, Jogg- und Rennmischung,
  jeweils bei der Geschwindigkeit ihrer Vorwärtsanimation. Gleich schnelle Stufen werden eine (Joggen und Rennen teilen
  sich oft dieselben Animationen).
- Jede Stufe wird eine zyklische Mischung über `Direction` (0 bis 1, im Uhrzeigersinn, wie in Fallout 4). Jede Animation
  steht bei der Richtung, in die sie tatsächlich läuft.
- Richtung und Geschwindigkeit stammen aus der Wurzelbewegung der Animationen (`hkaDefaultAnimatedReferenceFrame`).
  Dafür liest der Loader beim Übersetzen eines Graphen die Animationsdateien, die er abspielt, lose oder aus Archiven.
  Fehlt eine Datei oder bewegt sie sich nicht, gilt die Richtung aus dem Namen (`WalkLeft`, `SneakWalk045`), sonst
  gleichmäßig verteilt; fehlt die Geschwindigkeit, gelten 80, 225 und 370 (Fallout-4-Mensch). Beides steht im Log.
- Achtwege-Mischungen haben zwei Familien, eine mit Blick nach vorn (310° bis 140°) und eine nach hinten (130° bis 320°).
  Wo sie sich überlappen, tauschen die beiden Animationen ihren Platz. Die Figur dreht sich so innerhalb von 10° um.
- Nicht übernommen: `fWalkJogTransitionSpeed` und `fTransitionDuration`. Ihre Bedeutung im Spiel ist unbekannt.

Geprüft: alle 133 Knoten unabhängig nachgebaut (`test/check_hkx.py --data`). 1.390 Richtungen liegen höchstens 12° neben
der echten Bewegung, die Geschwindigkeiten stimmen auf 1 %. 582 Clips ohne Bewegung (meist Clips ohne Animationsnamen
bei Maulwurfsmenschen, Hunden und Powerrüstung, die auch in Fallout 4 nichts abspielen) wurden nicht geprüft.
Schadenstest mit beschädigten Graphen und Animationen (`test/fuzz_hkx.cpp --data`) ohne Fund.

Die Graphen der Verbrannten, Supermutanten und Hunde spielen Animationen aus `..\Character\Animations`, also dem Ordner der
Fallout-4-Menschen. Sie lassen sich deshalb nicht einfach mitinstallieren, ohne die Menschen von Fallout 4 zu verändern.

### AnimTextData

Fallout 76 hat neuere Versionen dieser Textdateien. Übersetzt werden `AnimationOffsets` (5 nach 4), `ClipGeneratorData`
(8 nach 4), `AnimEventInfo` (7 nach 2) und `AnimationSpeedInfo`. Die übrigen Ordner sind gleich. Die Zahlennamen der
Dateien berechnen beide Spiele gleich aus den Pfaden in der Rasse; die Pfade müssen auch in Groß- und Kleinschreibung stimmen.

**Nicht mitinstallieren:** `BehaviorClipInformationAndSubgraphAnimationOffsetsSingleFile.txt` und die `DirList.txt`-Dateien
aus Fallout 76. Sie würden die von Fallout 4 ersetzen.

### Testpaket Opossum (`dist/FO76Loader Opossum`)

Enthält Spieldateien, nicht hochladen. 47 Originaldateien aus den offiziellen Archiven: Modell, Skelett, 22 Animationen,
Verhaltensgraphen, AnimTextData, Material, Texturen. Dazu `FO76LoaderOpossum.esp` mit Rasse, Haut, Körperteilen, Bewegung
und 19 Idle-Einträgen nach den Werten aus `SeventySix.esm`. Das Tier ist stumm: Stimme und Schritte gibt es in Fallout 4 nicht.
Aufruf in der Konsole, im Freien: `help Opossum 4 npc_`, dann `player.placeatme <Nummer> 3`. Nicht in einer der Testwelten,
dort fehlt das Navmesh zum Laufen.

Spieltest am 3.12.2026: Das Tier erscheint und läuft, die Engine hat alle 52 Havok-Ladevorgänge angenommen, kein Absturz.
Zwei Dinge sehen nach Fehlern aus, stammen aber aus den Originaldateien:

- Das Opossum hat sechs Beine (`L_Biceps` und `L_BicepsA`, ebenso rechts).
- Die Leiche lässt sich nicht ziehen („The item is too heavy to carry“). Fallout 4 zieht nur bis `fGrabMaxWeightWalking` = 100,
  die Ragdoll des Opossums wiegt in Fallout 76 190 (Katze 49,6, Todeskralle 175,3, in beiden Spielen gleich). Der Loader ändert
  Massen nicht.

### Testpaket Radtruthahn (`dist/FO76Loader Radtruthahn`)

Enthält Spieldateien, nicht hochladen. 172 Originaldateien aus den offiziellen Archiven: alle Dateien unter
`actors/radturkey` (Modelle, Skelett, 69 Animationen, Verhaltensgraphen), Materialien, Texturen und die elf AnimTextData-Dateien
des Projekts. Keine davon gibt es in Fallout 4. Dazu `FO76LoaderRadTurkey.esp` mit Rasse, Haut, Körperteilen, Bewegung und 48
Idle-Einträgen nach den Werten aus `SeventySix.esm`, Namen aus `SeventySix_en.strings` (im Spiel heißt er „Thrasher“).

- Der Kerngraph hat zwei Laufmischungen: Gehen bei 60,3 und Joggen bei 365,1 Einheiten/s, je vier Richtungen. Die Bewegung
  (`RadTurkey_Default_MT`) läuft vorwärts mit 75 (Gehen), 400 (Rennen) und 700 (Sprint), seitwärts gar nicht.
- Modell: `CharacterAssets\RadTurkey.nif` mit Federn. Fallout 76 nimmt das federlose Modell und setzt die Federn per
  Objekt-Mod darauf; das gibt es so in Fallout 4 nicht.
- Weggelassen: Angriffe, Zauber, die Waffe „Sonic Gobble“ und drei Idles unter einer Aktion, die es nur in Fallout 76 gibt.
  Das Tier greift nicht an und flieht. Stimme und Schritte fehlen wie beim Opossum.
- Aufruf in der Konsole, im Freien: `help Thrasher 4 npc_`, dann `player.placeatme <Nummer> 3`. Gehen sieht man beim
  Herumlaufen, Joggen, wenn man es anschießt.
