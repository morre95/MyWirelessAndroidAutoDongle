# Utvecklingsplan för Android Auto-dongeln

**Utvecklingsplan · 1 januari 2027 · Utgångspunkt `437227a`**

**Fortsätt här** · [Överlämning 1 januari 2027](../docs/handoffs/2027-01-01-dongle.md) med testbilder, verifierade resultat och nästa steg inför ljudprovet 1.9.

Första målet är att kunna spela musik via dongeln vid skrivbordet, markera när ljudet hackar och avgöra om ändrad Wi-Fi-prioritet hjälper. Samma mätningar ska senare kunna visas i webbläsaren och i en frivillig Android-app byggd med Flutter.

| Etapp | Det vi ska kunna demonstrera | Idéer i funktionskartan |
| --- | --- | --- |
| [1. Stabilitet och ljud](#etapp-1) | Testa utan bil, se var anslutningen stannar och jämföra två prioriteringar på samma kort. | 01–03, 13, 16 |
| [2. Anslutning](#etapp-2) | Välja rätt telefon och återhämta sig när telefonen eller bilen vaknar sent. | 04–06, 14–15 |
| [3. Lokal administration](#etapp-3) | Få en felrapport och ändra en inställning med säker återgång. Prova åtkomsten från Flutter. | 07–10, 12, 21 |
| [4. Underhåll](#etapp-4) | Återläsa inställningar, upprepa kompatibilitetsprov och prova en signerad uppdatering med automatisk återgång. | 11, 20 |
| [5. Mobilapp och tillval](#etapp-5) | Administrera dongeln från mobilen och fatta separata beslut om specialfunktioner. | 17–19, 21–24 |

Vi skriver egen kod i projektet. [aa-proxy-rs vid 8fc0b9e](https://github.com/aa-proxy/aa-proxy-rs/tree/8fc0b9e73753bcf9ee63bdebbb46ed24e29f6291) ger idéer till beteenden och testfall. Vi behåller C++-programmet [aawgd](../aa_wireless_dongle/package/aawg/src/), Buildroot och [gränsen mellan gemensam kod och kortspecifik konfiguration](../docs/adding-a-board.md). Android Auto ska fungera utan app, konto eller internetanslutning till en administrationstjänst. Bryggan för vidare innehållet oförändrat.

## Genomförande

| Spår | Genomfört lokalt | Återstår före godkännande |
| --- | --- | --- |
| [Etapp 1](../docs/hardware-validation/stage1.md) | Separata testbilder för Pi Zero 2 W och Radxa ZERO 3W, diagnos, ljudprotokoll och verktyg för DHU. | Kör bänkprov och ljudjämförelse 1.9 på de ursprungliga bilderna. |
| [Telefonval och USB 2.1–2.4](../docs/hardware-validation/stage2.md) | Kod och automatiska tester i en separat testversion. Båda försöken är avstängda från början. | Efter 1.9 provar vi ett val i taget med två telefoner och båda korten. 2.5 och 2.6 väntar på mätresultat. |
| [Rapport 3.1–3.2](../docs/admin-api.md) | Lokal rapport, frivillig incidentlagring, delade testfall och en fristående webbvisare. | Kontrollera verkliga loggar och resursåtgång. |
| [Nätprov 3.3 och prototyp 5.1](../apps/dongle_admin/README.md) | Flutter visar simulerade data. En lokal testserver kan köras på utvecklingsdatorn. | Mät lokal åtkomst från riktiga Android-telefoner. |
| [Ägarregistrering, TLS-tjänst och app 3.4–3.6, 5.2–5.3](../docs/admin-api.md) | SD-kortsverktyg (`tools/admin_provision.py`), frivilligt paket `aawg-admin` (avstängt vid normal start), lokal webbpanel med serviceläge/export samt Flutter med guidad registrering, certifikatpinning (SHA-256, datum, IP-SAN), Android Keystore och granskningsbar rapportdelning. | Verifiera på fysiskt kort (resursåtgång, FAT-rättigheter, tillfälligt servicenät), riktig Android-telefon (Keystore, delning, nätåtkomst) och verifierad webbläsartillit (webbläget över HTTPS förblir experimentellt tills provat). |

## Arbetsordning

- **Första leveransen** är en körbar testbänk och ett jämförbart ljudprotokoll. Börja med 1.1–1.3. Gör 1.4–1.5 parallellt med bänkprovet. Vänta med ändrade återförsök och automatisk återställning tills ljudmätningen är klar.
- **Två spår därefter.** När mätformatet är stabilt kan rapportering och läsbehörighet i etapp 3 utvecklas samtidigt som etapp 2. Flutter kan börja mot ett simulerat API. Telefonval och andra ändringar i appen väntar på motsvarande funktion i dongeln.
- **Uppdatering har ett eget beslut.** Mobilappen kan släppas utan trådlös uppdatering. En problematisk uppdateringslösning får inte försena stabilitetsförbättringar eller ersätta fungerande SD-kortsbilder.

Numren nedan är lokala planreferenser. Efter godkännande kan deluppgifterna föras över med beroenden och kontrollpunkter till [projektets GitHub Issues](../docs/agents/issue-tracker.md). Godkännandet av [Radxa-planen](plan.md) gäller bara det tidigare arbetet.

**S** motsvarar normalt 1–2 berörda filer, **M** 3–5 per deluppgift. Hårdvaruprov tar separat tid. Sökvägar utan prefix avser befintlig källkod i `aawg/src`, startskript i [den gemensamma kortkonfigurationen](../aa_wireless_dongle/board/common/rootfs_overlay/etc/) eller föreslagna nya kataloger från repots rot.

## Etapp 1

### Testa Android Auto utan bil

Vi bygger ett eget testverktyg för Linux i `tools/dhu/` med två anslutningslägen, testprofiler, tidsstämplade markeringar och en rapport per körning. [Googles Desktop Head Unit (DHU)](https://developer.android.com/training/cars/testing/dhu) visar Android Auto och tar emot styrning. Verktyget hittar en separat installerad DHU från Android SDK Manager. Vi distribuerar ingen Google-binär. Båda lägena kräver en fysisk Android-telefon.

| Läge | Koppling | Vad ett lyckat prov visar |
| --- | --- | --- |
| Referens | Telefon → USB → Linux-dator med DHU | Dator, Android Auto, ljud och inmatning fungerar tillsammans. Ett alternativ via ADB är också enbart referens. |
| Genom dongeln | Telefon ↔ Bluetooth och Wi-Fi ↔ dongel ↔ USB-dataport ↔ Linux-dator med DHU | Hela bryggan fungerar med denna testvärd om bild, ljud och styrning faktiskt fungerar. Detta återstår att bevisa. |

| ID | Efter | Arbete och berörda delar | Godkänt när |
| --- | --- | --- | --- |
| 1.1 S | – | Dokumentera installation och direktprov i `tools/dhu/README.md`. Aktivera utvecklarläget i Android Auto och starta DHU med `./desktop-head-unit --usb`. | Telefonen visar Android Auto på datorn. Tryck, ljud och ny anslutning fungerar. Spara versioner och resultat. |
| 1.2 S | 1.1 | Koppla ur telefonens datakabel. Anslut bara dongelns OTG-port till datorn. Kör först med dagens strategi, telefon först. Starta eller upprepa USB-sökningen när dongeln syns. | Dokumentera USB-identifiering, tillbehörsläge, första data i båda riktningarna samt bild, styrning och fem minuters ljud. Upprepa efter urkoppling på Pi och Radxa. |
| 1.3 M | 1.2 | Gör provet repeterbart med startverktyg, val av USB-enhet, två skärmprofiler och knappar eller kortkommandon för ljudhack och avslut i `tools/dhu/`. | Fel enhet eller saknad DHU ger tydligt besked. En körning ger en rapport med valt läge och tidslinje. En direktansluten telefon kan aldrig ge godkänt dongelprov. |

**Kontroll efter 1.3.** Visa en hel session med musik, kartvy och inmatning. Google beskriver direktkoppling till telefonen. Om DHU inte accepterar dongeln, prova strategin USB först separat. Avsluta DHU innan [befintligt USB-värdtest](../aa_wireless_dongle/board/radxa/zero3w/checks/aoa-host-test.py) används för att avgränsa felet till USB-start eller versionsutbyte. Ett godkänt versionsutbyte räcker bara för det delprovet. Behåll referensläget och gör det fulla ljudprovet i stillastående bil om bänken är blockerad.

### Gör start och ljudfel mätbara

| ID | Efter | Arbete och berörda delar | Godkänt när |
| --- | --- | --- | --- |
| 1.4 M | – | Ge varje försök ett lokalt ID och en monoton tidslinje i `aawgd.cpp`, `bluetoothProfiles.cpp`, `usb.cpp` och `proxyHandler.cpp`. | Loggen skiljer Bluetooth, Wi-Fi-besked, accepterad TCP, USB-start, aktivt tillbehör och första byte åt varje håll. Prov med alla tre anslutningsstrategierna visar korrekt ordning. |
| 1.5 M | 1.4 | Tolka `WifiStartResponse` och `WifiConnectStatus` i [bluetoothProfiles.cpp](../aa_wireless_dongle/package/aawg/src/bluetoothProfiles.cpp). Lägg till egna meddelandebeskrivningar i `proto/`, uppdatera `Makefile` och använd syntetiska testfall. | Framgång, avvisning, okänd status, timeout och avkortat svar skiljs åt. Okänt svar ger ingen falsk framgång och bryter inte på egen hand en fungerande förbindelse. |
| 1.6 S | 1.4 | Stäm av [ljudguiden](../AUDIO-TROUBLESHOOTING.md) och [README](../README.md) mot den [levererade konfigurationen](../aa_wireless_dongle/board/common/rootfs_overlay/etc/aawgd.conf) och radiomallarna. | Protokollet visar verklig kanal, band, WMM, diagnostik och TCP-val. Dokumentera att filen sätter diagnostik till 1 medan programmet väljer 0 om värdet saknas. |

**Kontroll efter 1.6.** Spara en oförändrad referensbild och mät även med instrumenteringen påslagen. Verifiera den nya radiokonfigurationen på Radxa V1.12M enligt [ADR-0001](../docs/adr/0001-radxa-zero3w-platform.md#upstream-sdio-configuration) före jämförelsen. Kontrollera bland annat rapporterad gräns vid SE och kanal 36. [Biltestet från oktober](../docs/hardware-validation/radxa-zero3w.md) gäller den tidigare konfigurationen. Mät användbar skärm separat från första byte.

### Undersök Wi-Fi-prioritet och ljudhack

Hypotesen är att köbildning **från dongeln till telefonen** ibland fördröjer kommunikationen så att ljudet påverkas. [Linux SO_PRIORITY](https://man7.org/linux/man-pages/man7/socket.7.html) gäller lokalt skickade paket. Det styr inte telefonens sändkö för ljud på väg till bilen. Vi kan prioritera hela denna utgående anslutning utan att identifiera ljudpaket. [Prioritet 5 i referensprojektet](https://github.com/aa-proxy/aa-proxy-rs/blob/8fc0b9e73753bcf9ee63bdebbb46ed24e29f6291/src/proxy.rs#L2117-L2138) är ett första försöksvärde.

| ID | Efter | Arbete och berörda delar | Godkänt när |
| --- | --- | --- | --- |
| 1.7 M | 1.5, 1.6 | Lägg till försöksvalet `AAWG_WIFI_PRIORITY` i `common.cpp/.h`, `aawgd.conf` och [proxyHandler.cpp](../aa_wireless_dongle/package/aawg/src/proxyHandler.cpp). Sätt endast på telefonens TCP-socket efter `accept`. | `off` är standard och lämnar prioriteten orörd. `5` sätts och läses tillbaka. Testa saknat, ogiltigt och nekat värde. Logga utfallet och fortsätt anslutningen även vid fel. |
| 1.8 M | 1.7 | Koppla [proxyDiagnostics.h](../aa_wireless_dongle/package/aawg/src/proxyDiagnostics.h), `aawgd-diagnostics` och körprotokollet till samma tidslinje. Kontrollera WMM-kö eller TID med tillgängliga drivrutinsräknare eller separat mätutrustning. | Två olika observationer redovisas per kort, socketvärde och faktisk trafikklass. Saknade mätvärden visas som okända. Inga nyttolaster sparas. |
| 1.9 S | 1.3, 1.8 | Kör jämförelsen nedan med DHU eller i bil om bänken saknar stöd. Spara en anonymiserad rapport per plattform i `docs/hardware-validation/`. | Rapporten redovisar varje körning, avvikande händelser och beslut per kort. Bänk och bil redovisas var för sig. |

**Varför två kort?** I [Pi:s brcmfmac](https://github.com/raspberrypi/linux/blob/21b410140c47ffab5668399f6f143c7d7b935c8b/drivers/net/wireless/broadcom/brcm80211/brcmfmac/core.c#L356-L363) kan prioritet 5 bevaras. Radxas AIC8800D80 kan [välja sändkö](https://github.com/radxa-pkg/aic8800/blob/fc7cbdd1791416c2457fa27a59e508bf325c9c3f/src/SDIO/driver_fw/driver/aic8800/aic8800_fdrv/rwnx_main.c#L1391-L1433) genom att [klassificera om paketen](https://github.com/radxa-pkg/aic8800/blob/fc7cbdd1791416c2457fa27a59e508bf325c9c3f/src/SDIO/driver_fw/driver/aic8800/aic8800_fdrv/rwnx_tx.c#L411-L426). Därför räcker det inte att `getsockopt` läser tillbaka 5. Om prioriteten försvinner kan en separat jämförelse av IP-märkning med DSCP bli aktuell efter kontroll av [kärnans klassificering](https://github.com/gregkh/linux/blob/85d82e0d7c2dfd3e75d34f35b7ebbf41f45c9c4e/net/wireless/util.c#L965-L1004).

**Försöksprotokoll för 1.9**

1. Börja på Pi Zero 2 W med 2,4 GHz. Upprepa separat på Radxa ZERO 3W med 5 GHz. Spela samma nedladdade ljud med telefonen direktansluten till testvärden och sedan via dongeln. Om båda hackar, undersök först ljudkällan och testvärden.
2. Använd samma systembild inom varje serie. Lås telefon, ljudspår, ljudutgång, placering, navigering, kabel, strömkälla, kanal, WMM, antal klienter, loggnivå och `TCP_NODELAY=1`. Ändra bara prioriteten. A är `off`, B är `5`.
3. Kör **A–B–B–A** följt av **B–A–A–B**, tio minuter per pass efter lika lång uppvärmning. Starta om på samma sätt inför varje pass och exportera RAM-loggen före avstängning. Det ger 80 minuters lyssning per kort. Dölj om möjligt vald profil för lyssnaren.
4. Markera hörbara hack med tid från gemensam start. Jämför hack per minut, frånkopplingar, fördröjning, lokala TCP-omsändningar, Wi-Fi-omförsök, signalstyrka samt `write_max_us` och `write_ge20ms` i **båda** riktningarna. Jämför förändringar av räknare under passet. 20 ms är en diagnostikgräns. Kontrollera även USB-skrivningar mot bilen vid varje hack.

| Körning | Kort, bild, telefon, värd | A/B, begärt, avläst, kö | Minuter, hack och tider | TCP, radio, USB | Avbrott och anmärkning |
| --- | --- | --- | --- | --- | --- |
| … | … | … | … | … | … |

**Kontroll efter 1.9.** Föreslagen gräns för ett utökat bilprov är minst tre hack sammanlagt i A-passen i vartdera blocket, minst 30 procent färre hack per minut med B i båda blocken, bekräftad köändring och inga nya avbrott. Det är ett urvalskriterium för fler tester. Utan reproducerbart fel eller verifierad köändring blir resultatet osäkert. Behåll `off` som standard. Vid utebliven effekt går nästa prov mot exempelvis USB-väntan, radiokanal eller telefonens ljudkälla, en faktor i taget.

### Visa status och upptäck stopp

| ID | Efter | Arbete och berörda delar | Godkänt när |
| --- | --- | --- | --- |
| 1.10 M | 1.5 | Koppla status till en valfri lysdiod via kortets konfiguration och en gemensam statusmodul. | Simulera väntan på telefon, väntan på bil, trafik åt båda håll och fel. Verifiera mönstren på ett kort med ledig diod. Utan diod fungerar anslutningen som tidigare. |
| 1.11 M | 1.9 | Övervaka pågående läsningar och skrivningar oberoende av att de returnerar i `proxyHandler.cpp` och `proxyDiagnostics.h`. Behåll befintlig TCP-tidsgräns. | Testa blockerad skrivning åt båda håll, halv ram och tyst förbindelse. Varningen visar riktning och ålder. Den nya övervakningen får bara logga. |
| 1.12 M | 1.11 | Villkorat försök med avbrytbar överföring och begränsad återstart i `proxyHandler.cpp`, `aawgd.cpp` och `tests/`. | Inför först efter granskade falsklarm. Ett injicerat stopp stänger en session och frigör båda trådarna. Samtal, pausad musik och stilla karta ger ingen ny frånkoppling. |

**Kontroll efter 1.12.** Visa att normal drift fungerar utan lysdiod och med automatisk återställning avstängd. Om stopp inte kan särskiljas från normal väntan stannar vi vid 1.11. Etapp 2 kan fortsätta.

## Etapp 2

### Välj telefon och hantera sena anslutningar

Utgå från [dagens Bluetooth-hantering](../aa_wireless_dongle/package/aawg/src/bluetoothHandler.cpp) och [anslutningsloopen](../aa_wireless_dongle/package/aawg/src/aawgd.cpp). Behåll ordinarie parkoppling och de tre strategierna. Prova ändringarna var för sig mot tidslinjen från etapp 1.

| ID | Efter | Arbete och berörda delar | Godkänt när |
| --- | --- | --- | --- |
| 2.1 M | 1.9 | Skilj parkopplade enheter från telefoner som klarat Android Auto. Spara senast fungerande telefon i `/persist` först efter exempelvis 60 s stabil trafik åt båda håll. | Testa första start, befintliga parkopplingar, förlorad ström och trasig historik. Skriv endast vid ändring och behåll alltid möjlighet till ny parkoppling. |
| 2.2 M | 2.1 | Låt `bluetoothHandler.cpp` prioritera engångsval, sedan senast fungerande telefon och därefter övriga kandidater i turordning. | Två telefoner på plats, favoriten borta och en sent anländ favorit ger förväntat val. En aktiv session får aldrig tas över. |
| 2.3 M | 2.2 | Ersätt fast väntan på 20 s mellan omgångar med avbrytbara försök och begränsad ökande väntan. Håll hanteringen av inkommande svar fri. | Test med simulerad klocka visar ett tak, ingen tät loop och avbrott när en annan telefon ansluter. Jämför tider med en respektive två telefoner. |

**Kontroll efter 2.3.** Kör två förarbyten åt båda håll och fem återanslutningar med bara en telefon. Kontrollera samtalsljud och att en tidigare parkopplad telefon fortfarande kan ansluta efter uppgradering.

| ID | Efter | Arbete och berörda delar | Godkänt när |
| --- | --- | --- | --- |
| 2.4 M | 1.9 | Skilj väntan på bilens USB-start från väntan på aktiverat tillbehör i `usb.cpp`, `uevent.cpp` och `proxyHandler.cpp`. Prova ett extra försök för sen start. | Testa sen begäran, utebliven aktivering, urdragen kabel och normal väntan med USB först. Ett försök kan avbrytas utan kvarhängande trådar. |
| 2.5 M | 2.4 | Prova en namngiven USB-profil vid dokumenterat bilproblem. Börja med stabil identitet per dongel i `S92usb_gadget`. Utvärdera direkt tillbehörsläge först i ett separat prov. | Dokumentera bil, fel och resultat. Standardprofilen med MTP går att återställa från SD-kort. Upprepa USB-test och bilprov med bägge profilerna. |
| 2.6 M | 2.3, 2.4 | Prova snabb återanslutning i `aawgd.cpp` och Bluetooth-hanteraren endast när strömmen är kvar. | Efter upprepade korta fel används full återstart av anslutningen. Mät återanslutningstid, samtal och röststyrning. Behåll försöket avstängt om förbättring saknas. |

**Kontroll efter 2.6.** Skilj strömavbrott från tappad Wi-Fi-länk med bibehållen ström. Släpp bara profiler med ett reproducerat problem och ett godkänt omprov. Specialfallen i 2.5–2.6 får skjutas upp utan att blockera administrationen.

## Etapp 3

### Lokal webbsida och gemensamt gränssnitt

Webbläsaren och Flutter använder samma versionssatta JSON-gränssnitt, föreslaget under `/api/v1`. En liten separat tjänst i `aa_wireless_dongle/package/aawg-admin/` körs utan rootbehörighet. Den läser en begränsad statusbild från `aawgd` och får begära ett fåtal namngivna åtgärder via en lokal socket. En långsam klient får aldrig blockera ljud eller USB. Inga godtyckliga sökvägar, skalkommandon eller uppladdade konfigurationsskript accepteras.

| ID | Efter | Arbete och berörda delar | Godkänt när |
| --- | --- | --- | --- |
| 3.1 M | 1.8 | Bygg en begränsad ringbuffert i RAM och en tillåten lista med rapportfält från `aawgd-diagnostics`. Erbjud frivillig lagring av senaste incident med storleksgräns i `/persist`. | En fylld buffert roterar. Testdata med telefonnamn, adresser, lösenord och nycklar saknas i exporten. Permanent lagring är avstängd från början och kan rensas. |
| 3.2 S | 3.1 | Beskriv status, version, tillgängliga funktioner, händelser och rapport i `docs/admin-api.md` med delade testdata i `tests/fixtures/`. | Både webb och app kan visa frånkopplad, aktiv, okänd och felande enhet samt hantera saknade valfria fält och inkompatibel version. |
| 3.3 M | 3.2 | Prova Flutter på en riktig Android-telefon mot en lokal testtjänst. Testa Wi-Fi utan internet, mobildata på, samma telefon under Android Auto samt annan telefon efter avslutad session. | Dokumentera vilka lägen som når tjänsten, tidsgränser och hur klienten tappar och återfår kontakt. Tvinga aldrig om övrig telefontrafik. |

**Kontroll efter 3.3.** Bestäm vilka kombinationer som stöds. Utgå från administration när bilen står still och projektionen är avslutad. Om den aktiva telefonen saknar nätväg visas en guide för serviceläget. En andra telefon eller dator ska också kunna användas. Livestatus under körning utlovas först efter mätning.

| ID | Efter | Arbete och berörda delar | Godkänt när |
| --- | --- | --- | --- |
| 3.4 M | 3.2 | Prova ägarregistrering via fysisk åtkomst till `WirelessAA` på SD-kortet. Ett lokalt installationsverktyg förbereder unika uppgifter för serviceläge, engångskod och verifierbar enhetsidentitet. | Normal start öppnar ingen administration. Testa tidsgräns, förbrukad kod, fel enhet och spärr efter upprepade fel. Ägaren kan återkalla åtkomst och öppna ett nytt tidsbegränsat fönster via SD-kortet. |
| 3.5 M | 3.3, 3.4 | Anslut tjänsten till en skrivskyddad statusbild. Begränsa åtkomst till servicelägets nät, verifierad TLS och autentiserad ägare. Använd etablerade bibliotek. | Varje klient som får åtkomst verifierar rätt enhet utan att koppla bort certifikatkontroll. Testa fel certifikat, utgången session och långsam klient. Nekad åtkomst påverkar inte bryggan. |
| 3.6 M | 3.5 | Visa fas, tid, senaste fel, version och anonymiserad rapport i en liten lokalt levererad webbpanel. | Sidan fungerar utan internet och visar tydligt när data är gamla. Rapporten går att granska före export. Mät extra RAM, processorlast och uppstartstid på Pi Zero 2 W. |

**Kontroll efter 3.6.** Demonstrera ett fel från start till läsbar rapport. Lös förtroendet för webbläsarens certifikat redan i prototypen. Saknas en praktisk verifierad väg får webbläget vänta. Standardläget behåller slumpat Wi-Fi-lösenord, separat administratörsbehörighet och avstängd SSH.

### Ändra inställningar utan att förlora kontakten

[rcS](../aa_wireless_dongle/board/common/rootfs_overlay/etc/init.d/rcS) läser `aawgd.conf` som skalkod före övriga startskript. `/boot` är normalt skrivskyddat. Förslaget är att behålla filen på SD-kortet som bas. Efter `S00persist` läses validerade lokala val från en separat datafil i `/persist`. Samma effektiva värden ska nå `S39hostapd_conf` och `S93aawgd`. Ett manuellt ändrat basvärde på kortet ska vinna över äldre lokala val för samma fält. Ett återställningsval på kortet ska kunna ignorera samtliga lokala ändringar.

| ID | Efter | Arbete och berörda delar | Godkänt när |
| --- | --- | --- | --- |
| 3.7 M | 3.5 | Börja med läsning och ändring av en inställning, exempelvis diagnostik, via API och tillgänglig klient. Spara atomiskt och ange när ändringen träder i kraft. | Prova omstart, trasig fil, full lagring och manuell ändring på SD-kortet. Okända fält och skalkod avvisas. Skydda ändringar mot förfrågningar från andra webbplatser. |
| 3.8 M | 3.7, 1.9 | Lägg till validerade val för land, kanal och godkända testprofiler. Visa aktivt och föreslaget värde. Använd ny nätkonfiguration först vid nästa start med bekräftelsefrist. | Ogiltig kombination för kort eller land avvisas. Telefonens nätuppgifter stämmer med accesspunkten. Om klienten inte återkommer eller strömmen bryts före bekräftelse återställs senaste fungerande val. |
| 3.9 M | 3.7, 2.3 | Visa kända och parkopplade telefoner. Erbjud nästa telefon, paus till nästa start, återuppta och bekräftad borttagning av en parkoppling. | Tvåtelefonstest visar rätt turordning. Borttagning rensar också historiken för rätt enhet. Dubbla anrop är ofarliga och ingen aktiv session avslutas av misstag. |

**Kontroll efter 3.9.** Koppla bort klienten mitt i ett kanalbyte och starta om. Verifiera först automatisk återgång och sedan återställning via SD-kortet. Stoppa administrationstjänsten och bekräfta att den vanliga Android Auto-anslutningen fungerar.

## Etapp 4

### Säkerhetskopiering och kompatibilitet

| ID | Efter | Arbete och berörda delar | Godkänt när |
| --- | --- | --- | --- |
| 4.1 M | 3.8 | Exportera versionsmärkta inställningar ur administrationstjänsten. Granska skillnader före import och använd samma validering och återgång som vid vanliga ändringar. | Export och återläsning ger samma tillåtna värden. Lösenord, ägaruppgifter, privata nycklar, Bluetooth-data och loggar saknas. Prova gammal version, skadad fil och kanal som saknas på mottagarkortet. |
| 4.2 M | 3.9, 4.1 | Dela upp återställning av inställningar, borttagning av parkopplingar och återkallad ägaråtkomst i separata val. | Förhandsvisning visar vad som försvinner. Avbruten bekräftelse ändrar inget. Nollställning av inställningar lämnar parkopplingar intakta. |
| 4.3 M | 1.3, 1.11, 2.4 | Lägg in syntetiska felprov i `tests/` och [byggflödet](../.github/workflows/build.yml). Spara en separat matris för verkliga prov i `docs/hardware-validation/`. | Ett fel i tidsgräns, återanslutning eller status syns i CI. Rapporten skiljer automatiska tester, bänkprov och bilprov och markerar kombinationer som ännu saknar prov. |

**Kontroll efter 4.3.** Återskapa inställningar på ett nytt SD-kort och parkoppla på vanligt sätt. Varje mätresultat ska kunna knytas till systembildens kontrollsumma, kortrevision, radioversion, telefon, Android Auto-version och testvärd.

### Signerade uppdateringar som separat pilot

Nuvarande [Pi-layout](../aa_wireless_dongle/board/raspberrypi/genimage.cfg.in) och [Radxa-layout](../aa_wireless_dongle/board/radxa/zero3w/genimage.cfg) har en startpartition, ett rotsystem och 32 MiB för `/persist`. Det saknas en andra startbar systemkopia. Börja med en särskild testbild på ett **reservkort för Radxa**, där startkedjan använder U-Boot. Utvärdera [RAUC:s signerade paket](https://rauc.readthedocs.io/en/latest/basic.html) och [kopplingen till starthanteraren](https://rauc.readthedocs.io/en/latest/integration.html). Verktygsvalet är öppet tills vi har provat det på kortet.

| ID | Efter | Arbete och berörda delar | Godkänt när |
| --- | --- | --- | --- |
| 4.4 S | 4.3 | Rita en A/B-layout med två kompletta system, separat användardata, plats för uppdatering och bevarad `WirelessAA`. Dokumentera i `docs/adr/` efter beslut. | Redovisa utrymmesbehov, val av startpartition, startförsök, hälsokontroll och manuell räddning. Den gamla layouten behåller sin vanliga väg via ny SD-kortsbild. |
| 4.5 M | 4.4 | Bygg testbilden med alternativa startposter, kärna, enhetsträd, rotsystem och rätt monteringar i `board/radxa/zero3w/`. | Både A och B startar var för sig. Ett system som aldrig bekräftar lyckad start återgår automatiskt till föregående system. Kontrollera tjänster, radio och USB utan att kräva en närvarande telefon. |
| 4.6 M | 4.5 | Integrera ett etablerat uppdateringsverktyg i testbilden. Kontrollera signatur, kort, layout, versionspolicy och ledigt utrymme före installation till inaktiv kopia. | Fel kort, trasigt paket, okänd signatur och otillåten nedgradering avvisas. Privat signeringsnyckel hålls utanför repo och systembild. Prova återgång även efter en dataformatändring. |

**Kontroll efter 4.6.** Bryt strömmen på testbänken under överföring, skrivning, val av nästa system och första uppstart. Prova även skadat nytt system. Kräv återstart till fungerande version med bevarade inställningar och parkopplingar. Om ett fall fallerar fortsätter vi distribuera hela SD-kortsbilder.

| ID | Efter | Arbete och berörda delar | Godkänt när |
| --- | --- | --- | --- |
| 4.7 M | 3.6, 4.1, 4.6 | Efter godkänt strömavbrottsprov får webbpanelen överföra ett redan hämtat signerat paket i serviceläge. Visa förlopp, omstart, aktiv version och eventuell återgång. | Ingen uppdatering under projektion. Tappad klient skadar inget aktivt system. Upprepa strömproven och ordinarie bilprov med den uppdaterade bilden. |
| 4.8 M | 4.7 | Upprepa start- och återgångsprovet för Pi Zero 2 W med Pi:s egen startkedja. Planera ett separat steg per ytterligare kort. | Funktionen annonseras enbart för verifierade kort och layouter. Befintliga kort utan stöd får en länk till instruktionerna för SD-kort. |

**Kontroll efter 4.8.** Godkänn eller avstå från trådlös uppdatering per kort. Behåll fungerande reservbild och dokumenterad manuell återställning även efter godkänt resultat.

## Etapp 5

### Android-app i Flutter

Första versionen riktas till Android och finns i den föreslagna katalogen `apps/dongle_admin/`. Följ [Flutters arkitekturguide](https://docs.flutter.dev/app-architecture/guide) med vyer, vymodeller och ett gemensamt datalager som kan växla mellan testdata och den lokala tjänsten. Håll eventuell Android-specifik nätverkshantering avskild från gränssnittet. Appen administrerar dongeln och behövs aldrig för att starta Android Auto.

| ID | Efter | Arbete och berörda delar | Godkänt när |
| --- | --- | --- | --- |
| 5.1 M | 3.2, 3.3 | Skapa Flutter-projektet från nätprovet och bygg översikten mot testdata. Visa kort, version, anslutningsfas, senaste fel och tillgängliga åtgärder. | Automatiska vytester visar väntan, ansluten, frånkopplad, gammal information och inkompatibel version. |
| 5.2 M | 5.1, 3.5 | Lägg till guidad anslutning med engångskod eller lokalt skapad QR-kod. Verifiera enhetens identitet, lagra behörighet i plattformens skyddade lagring och erbjud glöm enhet. | Rätt enhet kan återanslutas. Fel identitet, nekad nätåtkomst, förbrukad kod och återkallad behörighet hanteras utan krasch eller läckta uppgifter. |
| 5.3 M | 5.2 | Visa tidslinje och anonymiserad rapport med förhandsgranskning och användarstyrd delning. | Appen och testklienten visar samma fel. Vid avbrott stannar uppdateringen och användaren ser tid för senaste kontakt. Ingen automatisk uppladdning. |

**Kontroll efter 5.3.** Prova en fysisk Android 16-telefon och en telefon med Android 17 eller senare. Följ [Androids regler för lokalt nätverk](https://developer.android.com/privacy-and-security/local-network-permission) för appens valda målversion. Vid direkt lokal anslutning på Android 17 med mål-API 37 eller högre ingår `ACCESS_LOCAL_NETWORK` i behörighetsflödet. Prova återkallelse, aktiva mobildata, nätbyte, bakgrund och återgång. Om särskild nätverksstyrning behövs ska den begränsas till administrationsanropen.

| ID | Efter | Arbete och berörda delar | Godkänt när |
| --- | --- | --- | --- |
| 5.4 M | 5.3, 3.9 | Lägg till telefonlistan, välj nästa telefon, pausa och glöm en parkoppling. | Genomför samma tvåtelefonstest som i etapp 2. Appen visar vilken telefon som påverkas och begär bekräftelse före borttagning. |
| 5.5 M | 5.3, 3.8 | Visa aktuella och väntande inställningar för nät, diagnostik och stödda ljudprofiler. Ändringar ska kunna förberedas före nästa testsession. | Genomför ett profilbyte och en misslyckad kanaländring med automatisk återgång. Ett kort utan prioriteringsstöd visar inget verkningslöst reglage. |
| 5.6 S | 5.4, 5.5 | Paketera en testversion med installationsguide och kompatibilitetslista. Kör `flutter analyze`, `flutter test` och integrationstest mot verklig dongel. | En ny användare kan ansluta, hitta ett fel, exportera rapport och byta telefon. Avinstallera appen och kontrollera att vanlig Android Auto fortfarande fungerar. |

**Kontroll efter 5.6.** Här finns en första komplett app. Säkerhetskopia kan läggas till efter 4.1. Uppdateringsvyn får aktiveras först när 4.7 har godkänts för aktuell modell och layout. Appen använder i så fall samma installationsflöde som webbsidan.

### Separata beslut för specialfunktioner

| ID | Efter | Utredning | Villkor för att gå vidare |
| --- | --- | --- | --- |
| 5.7 S | 1.9, 2.4 | Dokumentera enskilda fall för samtalsljud, antennval, ny USB-hantering med FunctionFS, telefon via kabel eller extra USB-enhet i `docs/hardware-validation/`. | Ett reproducerat fel eller ett konkret användningsfall, verifierat stöd för kortets portar och radio samt en väg tillbaka krävs per försök. |
| 5.8 S | 1.3 | Bedöm om testprofiler i DHU räcker för andra skärmstorlekar och inmatningssätt. Dokumentera återstående behov för kartor, ljud, fordonsdata och tillägg. | Granska fördröjning, integritet och kompatibilitet innan någon ny produktspecifikation föreslås. Ingen innehållsbearbetning eller ändring av bilens körbegränsningar ingår i denna plan. |

**Kontroll efter 5.8.** Sammanställ vilka försök som har mätbart värde, vilka som behöver ny hårdvara och vilka som läggs åt sidan. Behåll den transparenta bryggan i ordinarie utgåvor.

## Verifiering inför leverans

Kör relevanta tester vid varje kontrollpunkt och dokumentera avvikelser före nästa beroende steg. Vid ändringar i bryggan är följande befintliga tester en startpunkt från repots rot. Tidsgränstestet och C++-testet behöver kunna öppna en lokal TCP-anslutning på datorn.

```sh
python3 -B tests/proxy_timeout_test.py -v
python3 -B tests/radxa_aoa_host_test.py -v
outdir=$(mktemp -d /tmp/dongle-roadmap-verification-XXXXXXXX)
g++ -std=c++17 -Wall -Wextra -Werror -Iaa_wireless_dongle/package/aawg/src tests/proxy_diagnostics_test.cpp -o "$outdir/aawg-proxy-diagnostics-test"
"$outdir/aawg-proxy-diagnostics-test"
```

Bygg berörda mål enligt [byggguiden](../BUILDING.md). Vid ändrad C++-kod i ett återanvänt bygge följs även [anvisningen om ombyggnad av aawg](../AUDIO-TROUBLESHOOTING.md#build-and-install).

```sh
docker compose run --rm --build rpi02w
docker compose run --rm --build radxa-zero3w
```

| Nivå | Krav före en ordinarie utgåva |
| --- | --- |
| Bygge | Samtliga sex befintliga mål bygger på samma revision. Dokumentera kontrollsumman för varje testad bild. |
| Testbänk | Upprepa anslutning, bild, ljud, styrning, sen USB-start, kabelbrott, tappad radio och återanslutning. Redovisa vad DHU och USB-värdtestet faktiskt kunde verifiera. |
| Bil | På Pi Zero 2 W och Radxa ZERO 3W föreslås ny parkoppling, tio kalla starter under 30 s vardera till tryckbar Android Auto-skärm, fem strömåteranslutningar utan ny parkoppling och minst 30 min musik med navigering utan avbrott. Kontrollera också rattknappar, röststyrning och samtal åt båda håll. |
| Återgång | Verifiera normal drift med alla nya tillval avstängda, utan app och med administratörstjänsten stoppad. Spara senast fungerande systembild och en återställningsinstruktion. |

Den första frågan vid granskningen av resultatet är om ljudhacket går att upprepa genom dongeln och försvinner vid direktkoppling. Det avgör hur mycket tid vi bör lägga på Wi-Fi, USB respektive ljudkällan.
