# VHud Radio Wheel Alex-1.0.4-beta — variante SAUserTracks (Alex)

Rueda de radio estilo GTA V para GTA SA Android 2.10 (AML .so).

**Esta es una variante SEPARADA de la original (v1) y de la 2.0 (JPatch).** La original (1.9.x) trae su propio reproductor de User Tracks integrado. La 2.0 usa JPatch Mixtape (nativo). Esta variante **no trae reproductor propio ni usa JPatch**: la emisora 12 (User Tracks / Mixtape) suena con **SAUserTracks 1.8.4 de Alex**, y VHudRadio solo es la rueda, el panel, la lista y el nombre de la canción. **No instales las variantes juntas** (las tres se llaman `libVHudRadio64.so`: una pisa a la otra).

**Por qué delegar en Alex:** Alex es un reproductor externo completo (AMediaExtractor/MediaCodec + OpenSL, su propia playlist y su HUD) con 21 hooks que ya hacen todo lo necesario en la 12: activa Mixtape al entrar, bloquea la estática de resintonía (0x22) en los dos sitios, silencia la música nativa de la 12 y pone la textura del menú. VHudRadio **no vuelve a enganchar nada de eso** — enganchar dos veces lo mismo era el doble audio y la estática de la primera versión. El cambio a la 12 va por `CAERadioTrackManager::RetuneRadio` (la vía del dial, desde la 1.0.3) y pasa por el hook de Alex; el nombre, la lista y el salto de pista se leen de su API exportada (`radio_local_*`).

## Qué cambió en Alex-1.0.4 (el dial: redirect real + g_current sigue al dial)

- **El redirect del diag era un no-op y ahora llama de verdad.** El log decía "reaplicacion del menu: devolviendo a 12 (rueda)" pero la llamada estaba guardada por `ut_origStartRadio`, que en esta variante nunca se asigna (el hook de `StartRadio` no se instala: lo tiene Alex). El juego reaplicaba 13 al abrir el dial, el diag solo lo registraba, y el juego se quedaba en 13 hasta que Daniel cambiaba de emisora a mano — y cada 12→13→12 recreaba el reproductor de Alex (`opens` 4→1), que es la estática que volvía desde el dial. Ahora el redirect devuelve a la emisora de la rueda por la misma vía que `DoStartRadio` (`RetuneRadio` para la 12 con Alex, `StartRadio` para el resto), tope 3 por dial. La ventana ya no es 1 s de reloj sino 20 cuadros del diag (con el menú en pausa los cuadros van lentos y la segunda apertura del log 1.0.3 no redirigió). La fuente guardada que reaplica 13 no se pudo probar (MS+0x240, MS+0x244 y FrontEndMenuManager+0x35 dicen 12 en los volcados); `UT_UpdateSavedStation` ahora registra una vez por sesión si `gta_sa.set` no se pudo actualizar.
- **El dial ya muestra la emisora que suena.** `g_current` nunca se actualizaba con los cambios del dial (`RefreshCurrent` no corre con el dial abierto y el hook de `RetuneRadio` no existe en esta variante), así que los hooks de Render escribían MS+0x240 con la emisora vieja de la rueda. Ahora el diag adopta los cambios reales del dial (`g_current` sigue al dial); un cambio redirigido nunca se adopta, así que la reaplicación no puede secuestrar `g_current`.

## Qué cambió en Alex-1.0.3 (a la 12 por RetuneRadio, la vía del dial)

- **Daniel probó Alex solo a fondo y funciona bien (pasó de música y todo normal): la teoría de los `.m4a` que no abren queda débil — el disparo es de la rueda.** El cambio: a la 12 por `CAERadioTrackManager::RetuneRadio`, la vía del dial del juego, sin importar `modoCambio`. El hook de `RetuneRadio` de Alex es su camino diseñado (StopRadio ANTES de `StartRadio(12)`, estática propia al activar, `radio_local_start` directo), mientras su hook de `StartRadio` no hace StopRadio ni arranca el reproductor (depende del tick por cuadro). Solo la 12 y solo con Alex detectado; las demás emisoras siguen por `StartRadio` como siempre. El StopRadio previo de la 1.0.2 se mantiene.
- **Contadores del reproductor de Alex en la línea del índice** (solo lectura, offsets verificados en el binario 1.8.4): `opens=` (player+0x190, aperturas de pista con éxito) y `muestras=` (player+0xf0, muestras decodificadas). Si el índice salta sin que suba `opens`, las pistas fallan al abrir; si `opens` sube rápido con pocas muestras, el reproductor las quema.

## Qué cambió en Alex-1.0.2 (la compuerta 0x22 + diagnóstico)

- **La 1.0.1 sonaba igual de estática: el trago 0x22 nunca disparaba.** Los bloqueos miraban `g_current == 12`, pero `g_current` se pone DESPUÉS de `DoStartRadio`: durante `StartRadio(12)` seguía en 11. Ahora `DoStartRadio` pone `ut_mixTarget12=true` ANTES de llamar al juego al ir a la 12 (y `false` al ir a otra emisora) y la compuerta es (12 actual O destino 12).
- **Diagnóstico para encontrar de dónde sale la estática** (la de Daniel es CONTINUA bajo la música, no una ráfaga, y el índice de Alex salta: 45→18→30 con pos=-2 y len fijo): los primeros 10 eventos 0x22 se registran con el estado de la compuerta (`0x22 visto ... -> tragado/pasa`), un hook SOLO de log a `StartTrackPlayback` (nunca traga, siempre pasa al original) dice si la pista nativa sigue arrancando en la 12, y la línea del índice de Alex lleva marca de tiempo (`t=...ms`) para ver qué tan rápido salta.

## Qué cambió en Alex-1.0.1 (estática al entrar a la 12)

- **Sin estática al entrar a la 12.** DoStartRadio hace StopRadio ANTES de StartRadio(12) con Alex detectado (Alex solo lo hace en RetuneRadio y la rueda cambia por StartRadio, así la emisora anterior seguía sonando bajo la música de Alex), y los dos bloqueos 0x22 vuelven a instalarse en VHudRadio, tragando 0x22 solo con Alex detectado y en la 12 (Alex solo lo bloquea con su mixtape ya activo).

## Qué cambió en Alex-1.0.0 (respecto a la 2.0.36)

- **La 12 suena con SAUserTracks 1.8.4 de Alex.** Sin reproductor propio, sin JPatch.
- **Nombre y lista de la playlist DE Alex.** El nombre de la canción que suena sale de `radio_local_index` / `radio_local_name` de Alex, y la lista muestra su playlist en su orden real (incluido su shuffle). Si su reproductor aún no arrancó, la lista se forma escaneando sus carpetas.
- **Salto de pista por Alex.** La flecha `>` llama a `radio_local_skip(player, +1)` (y hay reintento a los 2 s si la pista no cambió). Sin Alex, el respaldo es StopTrack como en la 2.0.
- **Carpetas de música de Alex.** Las canciones van en `.../files/music` (datos del juego), `/storage/emulated/0/GTASA` o `/storage/emulated/0/Music/GTASA`. Formatos: MP3, WAV, OGG, FLAC, M4A.
- **Sin doble hook (salvo los 0x22, desde la 1.0.1).** VHudRadio no instala StartRadio, RetuneRadio, PlayTrack, ni la textura radio_TPLAYER ni los parches del menú: todo eso lo hace Alex. Los dos bloqueos 0x22 sí se instalan desde la 1.0.1, pero solo tragan 0x22 con Alex detectado y en la 12 (Alex solo los bloquea con su mixtape ya activo y la 0x22 al entrar se escapaba). `StartTrackPlayback` solo tiene un hook de diagnóstico desde la 1.0.2 (log, nunca traga). Solo quedan la sincronía de EMISORA, los 2 parches principales de la 12 (idempotentes), el swipe y el ocultado de botones/HUD.
- **Barra de progreso:** Alex traga la pista nativa, así que la posición/duración nativas pueden leer 0: la barra se oculta si no hay duración y no se inventa ningún progreso.

## Lo que ya NO hay en esta variante (lo tenía la original v1)

- El reproductor propio de User Tracks (la música de la 12 la pone Alex).
- Volumen propio de User Tracks (`volUT`): manda el slider RADIO del juego.
- Pausa de User Tracks al arrestarte o morir (busted/wasted): manda Alex / el juego, como en las demás emisoras.
- La carpeta `GTAVRadioMusic` ya no se escanea para música. Solo sigue valiendo `GTAVRadioMusic/boton/` para el icono propio del botón de la rueda.

## Qué hace (igual que la 2.0)

- Rueda de radio táctil de 13 segmentos (11 emisoras + User Tracks + Radio Off), como en GTA V.
- Botón flotante: 1 toque cambia a la siguiente emisora, 2 toques abren la rueda. La rueda también se abre con doble toque al claxon.
- Panel de personalización: colores, tamaño, opacidad, cámara lenta al abrir la rueda, iconos a color, y los interruptores: mostrar género, ocultar ventana de emisora, fondo de color de los iconos, animación al abrir, blur de fondo gaussiano (con barra), bloquear el juego con la rueda abierta, y modoCambio (forma de llamar a StartRadio: 0 normal, 1 aplazado 3 cuadros, 2 por CAudioEngine — **usa 0 o 1: el modo 2 no pasa por el hook de Alex**).
- Los iconos van INCRUSTADOS en el .so (no hace falta ninguna carpeta): los 28 PNG (14 normales + 14 a color) están dentro del .so y se cargan de memoria al arrancar. La carpeta `VHudRadio/radio/` (y `VHudRadio/radio_color/` para los de color) es opcional: solo sirve para reemplazar un icono por uno propio.
- Aviso de emisora al cambiar (icono + nombre), con su tamaño e interruptores en el panel. Compatible con AdvancedSettings.
- El radar, la vida y el dinero se ocultan mientras la rueda o el panel están abiertos.

## Requisitos

- GTA San Andreas 2.10 de 64 bits (Android).
- AML 1.4.1 o superior.
- **SAUserTracks 1.8.4 de Alex**: `libSAUserTrack64.so` en la carpeta de mods de AML. **Obligatorio para que suene la 12** (sin él, la rueda funciona para las emisoras 1–11; solo la 12 no tendrá música). Este repositorio **NO incluye el .so de Alex**: consíguelo de Alex (SAUserTracks 1.8.4).
- Las canciones de la 12 van en una carpeta de Alex (`.../Android/data/com.rockstargames.gtasa/files/music`, `/storage/emulated/0/GTASA` o `/storage/emulated/0/Music/GTASA`). Formatos: MP3, WAV, OGG, FLAC, M4A.
- SAUtils 1.6 o superior (recomendado): sin él, el botón de la rueda es el botón flotante del mod.

## Instalación

1. Copia `libVHudRadio64.so` a la carpeta de mods de AML.
2. Copia `libSAUserTrack64.so` (SAUserTracks 1.8.4 de Alex) a la carpeta de mods y pon tus canciones en una de sus carpetas (ver arriba). **No** en `GTAVRadioMusic` ni en carpetas `Mixtape`: esas son de otras variantes y Alex no las lee.
3. **No instales esta variante junto con la original v1 (1.9.x) ni con la 2.0 (JPatch):** elige una de las tres. Si tenías JPatch, quita su `libJPatch64.so` (también intentaría sonar en la 12).
4. Los ajustes se guardan en `data/configs/VHudRadio.ini` y el registro en `VHudRadioLog.txt` (en la carpeta data del juego).

## Créditos

- Rueda e iconos basados en V-HUD de Armando Gennari (MIT). Licencia original incluida en los paquetes de distribución.
- VHudRadio por Hunter09.
- SAUserTracks y Mixtape por Alex (la música de la 12 en esta variante es suya).

## Compilación

GitHub Actions compila el proyecto con el NDK (`Android.mk` / `Application.mk`) y publica el artefacto `VHudRadio` con el `.so` para arm64-v8a.
