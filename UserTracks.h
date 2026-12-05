// UserTracks.h - Soporte de emisora 12 (Mixtape de Alex) para VHudRadio Alex-1.0.0.
// Se incluye DENTRO de VHudRadio.cpp, despues de las globales que usa
// (Log, g_startTrack, g_trackManager, g_current, g_inVehicle, g_paused,
// g_userPause, g_codePause, aml). Todo es 'static': una sola TU.
//
// Alex-1.0.0 (2026-12-04, Daniel): la 12 la pone SAUserTracks 1.8.4 de Alex.
// VHudRadio NO instala los hooks que Alex ya tiene: StartRadio, RetuneRadio
// (TrackManager y CAudioEngine), los dos bloqueos 0x22
// (ReportFrontendAudioEvent y CAEFrontendAudioEntity::AddAudioEvent),
// StartTrackPlayback/PlayTrack, RadioSelection/textura ni los parches del
// menu. Sus funciones quedan definidas pero SIN instalar (Alex las instala;
// enganchar dos veces lo mismo es el doble audio y la estatica de la
// primera version). Lo que queda aqui: sincronia de EMISORA (dial),
// los 2 parches principales de la 12 (idempotentes: si Alex ya los puso,
// UT_Patch32 registra "ya aplicado"), swipe y botones con la rueda abierta,
// y el ctor/dtor de RadioSelection en version LIGERA (solo sincronia, sin
// textura ni parches del menu). Sin reproductor propio no hay lista de
// canciones propia, ni volumen propio (volUT), ni pausa en busted/wasted:
// en la 12 manda Alex, como en las demas emisoras manda el juego.
#pragma once


#include <dirent.h>
#include <dlfcn.h>
#include <link.h>
#include <pthread.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>  // v1.9.3 (Claude): SYS_gettid para la prioridad del hilo decodificador
#include <sys/resource.h>  // v1.9.3 (Claude): setpriority
#include <unistd.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
#include <chrono>

// ---- constantes ----
// ---- carpetas de musica (solo GTAVRadioMusic; se construyen en tiempo de
// ejecucion con el paquete detectado, g_pkgName / g_gameFilesDir) ----
// v1.4: la carpeta GTAVRadioMusic es la propia del mod (se crea sola).
// v1.9.14 (Daniel): la carpeta "music" vieja YA NO se usa (ni como
// respaldo): solo GTAVRadioMusic. Y las rutas usan el paquete real del
// juego (Rehan: com.rockstargames.gtasa2/gtasa23), no el fijo
// com.rockstargames.gtasa.
static const int UT_NUM_MUSIC_DIRS = 6;
static char UT_MUSIC_DIRS[6][512];
static void UT_BuildMusicDirs() {
    static bool done = false;
    if (done) return;
    done = true;
    snprintf(UT_MUSIC_DIRS[0], sizeof UT_MUSIC_DIRS[0], "%s/GTAVRadioMusic", g_gameFilesDir.c_str());
    snprintf(UT_MUSIC_DIRS[1], sizeof UT_MUSIC_DIRS[1], "/sdcard/Android_unprotected/data/%s/files/GTAVRadioMusic", g_pkgName.c_str());
    snprintf(UT_MUSIC_DIRS[2], sizeof UT_MUSIC_DIRS[2], "/storage/emulated/0/Android_unprotected/data/%s/files/GTAVRadioMusic", g_pkgName.c_str());
    snprintf(UT_MUSIC_DIRS[3], sizeof UT_MUSIC_DIRS[3], "/sdcard/Android/data/%s/files/GTAVRadioMusic", g_pkgName.c_str());
    snprintf(UT_MUSIC_DIRS[4], sizeof UT_MUSIC_DIRS[4], "/storage/emulated/0/Android/data/%s/files/GTAVRadioMusic", g_pkgName.c_str());
    snprintf(UT_MUSIC_DIRS[5], sizeof UT_MUSIC_DIRS[5], "/storage/emulated/0/GTAVRadioMusic");
}
// Crea la carpeta GTAVRadioMusic (la primera que se pueda) para que el
// usuario tenga donde poner la musica sin crearla a mano. Solo lo intenta
// una vez por sesion; si ya existe alguna, no hace nada.


// ---- radio por la TABLA del juego (2.0.4, Daniel) ----
// El juego decide si un vehiculo tiene radio por su tabla
// gVehicleAudioSettings (CAEVehicleAudioEntity::GetVehicleAudioSettings,
// libGTASA 2.10, 0x4895a4: entrada 0x24 bytes, RadioNum en +0x1A,
// RadioType en +0x1B). La tabla esta en .rodata, base del modelo 400 en
// libGTASA+0x74C928 (decodificado del ADRP de la funcion; verificado
// contra el lib 2.10 local: patrulla 596 -> 13/3, bici 509 -> 13/1,
// Hunter 425 -> 0/0, Admiral 445 -> 2/0; 165 modelos con emisora 1-11,
// 47 con RadioNum 13). La regla es RadioNum: 0..11 tiene radio, 13 no
// (eso es lo que el juego pone al entrar). La 2.0.1-2.0.3 leian un byte
// en veh+0x458+0x9B que vale 0 en TODOS los vehiculos (log 2.0.3: bici
// 509, Admiral 445 y patrulla 596 leyeron 0): esa no era la RadioType.
// GetVehicleAudioSettings NO se llama (SIGILL en este telefono); se lee
// la tabla directo, validando con mincore. Sin tabla valida -> fail-open.
static bool UT_IsMapped(const void* p) {
    uintptr_t a = ((uintptr_t)p & 0x00FFFFFFFFFFFFFFULL) & ~0xFFFULL;
    unsigned char vec = 0;
    return mincore((void*)a, 0x1000, &vec) == 0;
}
static uintptr_t UT_GameLibBase() {
    static uintptr_t base = 0;
    if (base) return base;
    struct Ctx { uintptr_t base; } c = {0};
    dl_iterate_phdr([](struct dl_phdr_info* i, size_t, void* d) -> int {
        Ctx* x = (Ctx*)d;
        if (i->dlpi_name && strstr(i->dlpi_name, "libGTASA.so")) { x->base = i->dlpi_addr; return 1; }
        return 0; }, &c);
    base = c.base;
    return base;
}
// Valida la tabla una vez: el modelo 400 (Landstalker) debe tener
// RadioNum 1..11 y el 596 (patrulla) RadioNum 13. Si no coincide, la
// tabla no es la de este lib y no se usa (fail-open).
static bool UT_AudioTableOK() {
    static int ok = -1;
    if (ok >= 0) return ok == 1;
    ok = 0;
    uintptr_t b = UT_GameLibBase();
    int rn400 = -2, rn596 = -2;
    if (b) {
        const char* e400 = (const char*)(b + 0x74C928 + 0x1A);
        const char* e596 = (const char*)(b + 0x74C928 + (596 - 400) * 0x24 + 0x1A);
        if (UT_IsMapped(e400)) rn400 = (int)*(const signed char*)e400;
        if (UT_IsMapped(e596)) rn596 = (int)*(const signed char*)e596;
    }
    ok = (rn400 >= 1 && rn400 <= 11 && rn596 == 13) ? 1 : 0;
    if (!ok) Log("  radio: tabla de audio no coincide (400=%d 596=%d), se asume radio", rn400, rn596);
    return ok == 1;
}
// Byte de la tabla de audio de un modelo (+0x1A RadioNum, +0x1B
// RadioType); -2 = sin lectura (modelo fuera de rango, tabla no valida
// o no mapeada).
static int UT_AudioTableByte(int model, int off) {
    if (model < 400 || model > 611) return -2;
    if (!UT_AudioTableOK()) return -2;
    uintptr_t b = UT_GameLibBase();
    if (!b) return -2;
    const char* e = (const char*)(b + 0x74C928 + (model - 400) * 0x24 + off);
    if (!UT_IsMapped(e)) return -2;
    return (int)*(const signed char*)e;
}
// RadioNum del vehiculo del jugador (0..11 = emisora, 13 = apagada, -2 = sin lectura).
static int UT_VehicleRadioNum() {
    if (!FindPlayerVehicle) return -2;
    void* veh = FindPlayerVehicle(-1, false);
    if (!veh || !UT_IsMapped((const char*)veh + 0x32)) return -2;
    int model = (int)*(const uint16_t*)((const char*)veh + 0x32);
    return UT_AudioTableByte(model, 0x1A);
}
// RadioType del vehiculo del jugador (0 civil, 1 especial, 3 emergencia, -1 sin radio, -2 = sin lectura).
static int UT_VehicleRadioType() {
    if (!FindPlayerVehicle) return -2;
    void* veh = FindPlayerVehicle(-1, false);
    if (!veh || !UT_IsMapped((const char*)veh + 0x32)) return -2;
    int model = (int)*(const uint16_t*)((const char*)veh + 0x32);
    return UT_AudioTableByte(model, 0x1B);
}
// El vehiculo del jugador tiene radio? Por la tabla: RadioNum 0..11.
// -2 (sin lectura) -> fail-open (no bloqueado).
static bool UT_VehicleBlocked() {
    int rn = UT_VehicleRadioNum();
    if (rn == -2) return false;
    return rn < 0 || rn > 11;
}
// Modelo del vehiculo del jugador (-1 si no hay vehiculo). Solo para el log.
static int UT_PlayerVehicleModel() {
    if (!FindPlayerVehicle) return -1;
    void* veh = FindPlayerVehicle(-1, false);
    if (!veh) return -1;
    return (int)*(const uint16_t*)((const char*)veh + 0x32);
}
static int UT_BlockedModel() { return UT_PlayerVehicleModel(); }

// ---- estado (solo dial/hooks; sin reproductor) ----
static bool ut_inAudioMenu = false;  // v1.9.12: la pantalla de seleccion de radio (opciones de sonido) esta construida
static bool ut_inAudioScreenCtor = false;  // v1.9.49: dentro del ctor de AudioScreen (ahi corre el reapply C2Ev; fuera de el, un RetuneRadio es un toque del usuario)
static bool ut_renderingEmisora = false;  // v1.9.41: SettingSelection::Render esta dibujando la fila EMISORA (idx 14) en este instante
static bool ut_userStationCmd = false;        // v1.8: el cambio lo pidio el usuario (rueda/boton), no el juego al entrar
// Alex-1.0.4: estas tres se declaran AQUI (antes de UT_DiagTick) porque el
// redirect del diag las usa; antes vivian mas abajo (ut_stopRadio junto al
// hook de StartRadio, ut_alexReady/ut_mixTarget12 junto a los bloqueos 0x22)
// y el compilador las veia sin declarar en UT_DiagTick (lo pesco el harness).
typedef void (*StopRadioTrackFn)(void*, void*, unsigned char);  // StopRadio(trackMgr, settings*, u8)
static StopRadioTrackFn ut_stopRadio = nullptr;
static bool ut_alexReady = false;   // Alex detectado (lo pone AlexDetect() al resolver radio_local_*)
static bool ut_mixTarget12 = false; // DoStartRadio lo pone ANTES de llamar al juego cuando el destino es 12
static bool* ut_loadingActive = nullptr;     // CLoadingScreen::m_bActive (si resuelve)
static bool* ut_cutsceneRunning = nullptr;  // 2.0.24: CCutsceneMgr::ms_running (si resuelve)
static bool* ut_cutsceneProcessing = nullptr;  // 2.0.25: CCutsceneMgr::ms_cutsceneProcessing (si resuelve)
static int* ut_cutscenePlayStatus = nullptr;  // 2.0.27: CCutsceneMgr::ms_cutscenePlayStatus (int, si resuelve)
static bool* ut_hudVitalStats = nullptr;  // 2.0.29: CHud::bDrawingVitalStats (si resuelve)
static void* ut_theCamera = nullptr;  // 2.0.31: TheCamera (CCamera global, libGTASA+0xbba8d0)

// ---- hook de StartRadio ----
static StartRadioTrackFn ut_origStartRadio = nullptr;
static bool ut_hookInstalled = false;
// DisplayRadioStationName del juego (muestra el nombre de la estacion en el
// HUD, como "K-JAH WEST"). En la 12 mostraria "Radio Off" (la nativa es 13).
// El display lee el campo de estacion DIRECTO del manager (el getter esta
// inlined y el hook del getter no le afecta): el campo esta en DOS offsets,
// 0xAD y 0xE9, hallados por los volcados de 256 bytes (los dos valen lo mismo
// que la estacion en los 14 volcados del log VHudRadioLog_2_ng22.txt).
// Mientras suena el reproductor se pone 12 en los dos solo durante la llamada
// para que muestre "User Tracks", y se restaura despues.
// ---- v1.9.24: DIAGNOSTICO DE EMISORA (solo LEE memoria; no cambia nada del juego) ----
// El log de la 1.9.23 mostro que al entrar y salir de opciones de sonido SIN
// tocar nada, la emisora real paso de CSR (8) a Radio X (7): el juego vuelve a
// aplicar una emisora guardada que la rueda no actualiza, y AudioEngine+0x149
// (lo que se sincronizaba) NO es esa variable. Aqui se vuelcan los objetos del
// juego a VHudRadioDump.txt (solo las lineas con algun byte distinto de cero) al
// abrir y cerrar el dial y cada vez que la emisora cambia dentro o justo despues
// del menu. Con eso se ve que byte guarda la emisora del menu.
static void* ut_menuManager = nullptr;
static void* ut_mobileSettings = nullptr;  // v1.9.27: MobileSettings::settings (su +0x240 es lo que reaplica el dial)
static void* ut_mobileSettingsReal = nullptr;  // v1.9.46: el settings que el juego lee via GOT 0x851498 (puede diferir de GetSym)
// v1.9.46: escribir MS+0x240/MS+0x244 en AMBOS objetos settings (GetSym y GOT),
// por si el juego lee uno distinto al que resuelve GetSym.
static void UT_WriteMS240(int station) {
    if (station < 1 || station > 13) return;
    if (ut_mobileSettings) {
        *(int*)((char*)ut_mobileSettings + 0x240) = station;
        *(int*)((char*)ut_mobileSettings + 0x244) = station;
    }
    if (ut_mobileSettingsReal && ut_mobileSettingsReal != ut_mobileSettings) {
        // v1.9.47: validar que el objeto Real parezca un settings (su +0x240
        // debe ser una emisora plausible 0..13) antes de escribir; si no lo
        // es, no tocarlo (evita un cierre por escribir en memoria ajena).
        int curReal = *(int*)((char*)ut_mobileSettingsReal + 0x240);
        if (curReal >= 0 && curReal <= 13) {
            *(int*)((char*)ut_mobileSettingsReal + 0x240) = station;
            *(int*)((char*)ut_mobileSettingsReal + 0x244) = station;
        }
    }
}
static int ut_diagPipe[2] = {-1, -1};
static int ut_diagWatch = 0;                    // cuadros que se vigila la emisora tras cerrar el dial
static std::chrono::steady_clock::time_point ut_lastRetuneAt = std::chrono::steady_clock::time_point();  // v1.9.25: ultimo RetuneRadio (tap en el dial)
static std::chrono::steady_clock::time_point ut_lastUserPressAt = std::chrono::steady_clock::time_point();  // v1.9.50: ultimo RetuneRadio por TAP del usuario (no por el reapply del ctor: el getter va con retraso tras un tap y el redirect del diag lo tomaba por reaplicacion y forzaba la emisora, lo que se veia como revertir/trabarse al pasar rapido)
static std::chrono::steady_clock::time_point ut_dialOpenedAt = std::chrono::steady_clock::time_point();  // v1.9.26: cuando se abrio el dial (la reaplicacion es inmediata)
static int ut_diagRedirects = 0;             // v1.9.25: redirecciones hechas en este dial (tope 3)
static int ut_diagTicksSinceOpen = 0;        // Alex-1.0.4: cuadros del diag desde que se abrio el dial (la ventana del redirect se mide en cuadros, no en ms: con el menu en pausa los cuadros van lentos y la ventana de 1 s de reloj se acababa antes de detectar la reaplicacion, log 1.0.3 segunda apertura)
static int ut_diagLastA = -99, ut_diagLastT = -99;
static int ut_diagDumps = 0;                    // tope: el archivo no crece sin limite
// Lectura segura (si la direccion no es valida devuelve menos bytes en vez de cerrar el juego).
static size_t UT_SafeRead(const void* src, unsigned char* dst, size_t n) {
    if (ut_diagPipe[0] < 0 && pipe(ut_diagPipe) != 0) { ut_diagPipe[0] = ut_diagPipe[1] = -1; return 0; }
    size_t total = 0, chunk = 2048;
    while (total < n) {
        size_t want = n - total; if (want > chunk) want = chunk;
        ssize_t w = write(ut_diagPipe[1], (const unsigned char*)src + total, want);
        if (w <= 0) {                       // direccion invalida: reintentar con trozos mas chicos
            if (chunk <= 1) break;
            chunk /= 2; continue;
        }
        size_t got = 0;
        while (got < (size_t)w) { ssize_t r = read(ut_diagPipe[0], dst + total + got, (size_t)w - got); if (r <= 0) return total + got; got += (size_t)r; }
        total += (size_t)w;
    }
    return total;
}
static void UT_DiagObj(FILE* f, const char* name, const void* obj, size_t n) {
    if (!obj) { fprintf(f, "  %s: NULL\n", name); return; }
    static unsigned char buf[0x1000];
    if (n > sizeof(buf)) n = sizeof(buf);
    size_t got = UT_SafeRead(obj, buf, n);
    fprintf(f, "  %s @%p leidos=0x%zx\n", name, obj, got);
    for (size_t off = 0; off < got; off += 16) {
        size_t m = (got - off < 16) ? got - off : 16; bool any = false;
        for (size_t i = 0; i < m; i++) if (buf[off + i]) { any = true; break; }
        if (!any) continue;
        fprintf(f, "  %s +%03zx:", name, off);
        for (size_t i = 0; i < m; i++) fprintf(f, " %02x", buf[off + i]);
        fprintf(f, "\n");
    }
}
static void UT_DumpAll(const char* tag, const void* radioSel) {
    if (ut_diagDumps >= 16) return;
    std::string path = g_gameDataDir + "/VHudRadioDump.txt";
    FILE* f = fopen(path.c_str(), "a");
    if (!f) return;
    ut_diagDumps++;
    int a = (g_getStationAudio && g_audioEngine) ? (int)g_getStationAudio(g_audioEngine) : -1;
    int t = (g_getStationTrack && g_trackManager) ? (int)g_getStationTrack(g_trackManager) : -1;
    int ae = g_audioEngine ? ((const unsigned char*)g_audioEngine)[0x149] : -1;
    int tm1 = g_trackManager ? ((const unsigned char*)g_trackManager)[0xAD] : -1;
    int tm2 = g_trackManager ? ((const unsigned char*)g_trackManager)[0xE9] : -1;
    int m240 = ut_mobileSettings ? *(const int*)((const char*)ut_mobileSettings + 0x240) : -1;
    int m244 = ut_mobileSettings ? *(const int*)((const char*)ut_mobileSettings + 0x244) : -1;
    fprintf(f, "== #%d %s | audio=%d track=%d rueda=%d activo=%d | AE+0x149=%d TM+0xAD=%d TM+0xE9=%d MS+0x240=%d MS+0x244=%d\n",
            ut_diagDumps, tag, a, t, g_current, 0, ae, tm1, tm2, m240, m244);
    if (radioSel) UT_DiagObj(f, "RadioSelection", radioSel, 0x300);
    UT_DiagObj(f, "TrackManager", g_trackManager, 0x400);
    UT_DiagObj(f, "AudioEngine", g_audioEngine, 0x800);
    UT_DiagObj(f, "MenuManager", ut_menuManager, 0x1000);
    fclose(f);
    Log("UT: [diag] volcado #%d (%s) -> VHudRadioDump.txt", ut_diagDumps, tag);
}
// Cada cuadro: dentro del dial o hasta ~90 cuadros despues de cerrarlo, avisa
// y vuelca si la emisora que dice el juego cambia (aqui se ve cuando se reaplica la guardada).
static void UT_DiagTick() {
    if (ut_diagWatch <= 0 && !ut_inAudioMenu) { ut_diagLastA = ut_diagLastT = -99; ut_diagTicksSinceOpen = 0; return; }
    if (ut_inAudioMenu) ut_diagTicksSinceOpen++;
    // v1.9.29: mantener EMISORA sincronizada mientras el dial esta abierto.
    // El juego recarga MS+0x240 desde el archivo de ajustes mientras se dibuja
    // el menu (la 1.9.28 lo escribe al cambiar de emisora y al abrir el dial,
    // pero la recarga lo revierte despues y EMISORA queda en la guardada).
    // Escribirlo cada cuadro lo mantiene en la emisora de la rueda.
    // Alex-1.0.4: el hook que actualizaba g_current con los taps del dial NO
    // se instala en esta variante (el RetuneRadio lo tiene Alex), asi que
    // g_current lo sigue el propio diag abajo ("dial: g_current sigue al
    // dial"); el siguiente cuadro ya dibuja la emisora del dial.
    if (ut_inAudioMenu && g_current >= 1 && g_current <= 13) {
        UT_WriteMS240(g_current);
    }
    int a = (g_getStationAudio && g_audioEngine) ? (int)g_getStationAudio(g_audioEngine) : -1;
    int t = (g_getStationTrack && g_trackManager) ? (int)g_getStationTrack(g_trackManager) : -1;
    bool redirected = false;
    if (ut_diagLastA != -99 && (a != ut_diagLastA || t != ut_diagLastT)) {
        Log("UT: [diag] la emisora del juego cambio %d/%d -> %d/%d (dial abierto=%d, cuadros vigilados restantes=%d)",
            ut_diagLastA, ut_diagLastT, a, t, ut_inAudioMenu ? 1 : 0, ut_diagWatch);
        UT_DumpAll("cambio_de_emisora", nullptr);
        // Alex-1.0.4 (log 1.0.3, Daniel: estatica al abrir el dial + el dial
        // muestra la emisora anterior): DOS bugs aqui, probados en codigo.
        // (a) EL REDIRECT ERA UN NO-OP. El log decia "devolviendo a 12
        // (rueda)" pero la llamada estaba guardada por ut_origStartRadio,
        // que en esta variante NUNCA se asigna (el hook de StartRadio no
        // se instala: lo tiene Alex; no hay ninguna asignacion ni
        // aml->Hook a &ut_origStartRadio en todo el codigo). El juego
        // reaplicaba 13, el diag solo lo registraba, y el juego se quedaba
        // en 13 hasta que Daniel cambiaba de emisora a mano. Ahora el
        // redirect llama DE VERDAD, por la misma via que DoStartRadio
        // (1.0.3): RetuneRadio para la 12 con Alex (StopRadio antes, via
        // del dial de Alex), StartRadio para el resto. La fuente guardada
        // que reaplica 13 NO se pudo probar: MS+0x240, MS+0x244 y
        // FrontEndMenuManager+0x35 dicen 12 en los volcados #1/#2/#6/#7,
        // AudioEngine no cambia nada y TM+0x6c (direccion de retune de
        // Alex) es 0 siempre; queda el diagnostico de gta_sa.set abajo.
        // (b) LA VENTANA ERA DE RELOJ. La segunda apertura del dial en el
        // log 1.0.3 no redirigio aunque todo lo demas se cumplia: entre
        // el ctor y la deteccion paso mas de 1 s (cuadros lentos con el
        // menu en pausa). La ventana ahora se mide en CUADROS del diag
        // desde que se abrio el dial (20 cuadros: la reaplicacion se
        // detecta en los primeros 2-3; un tap humano necesita ver el dial
        // y reaccionar, asi que no cabe en los primeros cuadros). El
        // guarda de 500 ms de 1.9.50 (ut_lastUserPressAt) esta MUERTO en
        // esta variante: solo lo ponia el hook de RetuneRadio, que no se
        // instala; se quita y lo sustituye la ventana de cuadros.
        // Si el cambio NO se redirige (fuera de ventana o tope), es un
        // cambio real del dial (tap del usuario) o una reaplicacion tardia:
        // g_current LO SIGUE para que el dial dibuje lo que suena (antes
        // nunca se actualizaba con el dial abierto: RefreshCurrent no
        // corre con ut_inAudioMenu y el hook de RetuneRadio no existe).
        if (ut_inAudioMenu && a >= 1 && a <= 13 && g_current >= 1 && g_current <= 13 &&
            a != g_current && ut_diagRedirects < 3) {
            if (ut_diagTicksSinceOpen <= 20) {
                ut_diagRedirects++;
                Log("UT: [diag] reaplicacion del menu (%d -> %d): devolviendo a %d (REAL)", ut_diagLastA, a, g_current);
                ut_mixTarget12 = (g_current == 12);
                ut_userStationCmd = true;
                if (g_current == 12 && ut_alexReady && g_retuneTrack && g_trackManager) {
                    if (ut_stopRadio) ut_stopRadio(g_trackManager, nullptr, 0);
                    g_retuneTrack(g_trackManager, (signed char)g_current);
                } else if (g_startTrack && g_trackManager) {
                    g_startTrack(g_trackManager, (signed char)g_current, 0, 1.0f, 0);
                }
                ut_userStationCmd = false;
                redirected = true;
            }
        }
        if (!redirected && ut_inAudioMenu) {
            int adopted = (t >= 1 && t <= 13) ? t : a;
            if (adopted >= 1 && adopted <= 13 && adopted != g_current) {
                Log("UT: [diag] dial: g_current sigue al dial (%d -> %d)", g_current, adopted);
                g_current = adopted;
            }
        }
    }
    if (redirected) { ut_diagLastA = g_current; ut_diagLastT = g_current; }
    else { ut_diagLastA = a; ut_diagLastT = t; }
    if (ut_diagWatch > 0) ut_diagWatch--;
}

static void UT_Frame() {
    UT_DiagTick();  // v1.9.24: solo diagnostico/sincronia de emisora; sin reproductor no hay nada que pausar/reanudar
}


// ---- hook de StartRadio ----
// Alex-1.0.0: las funciones UT_StartRadio_hook, UT_RetuneRadio_hook,
// UT_AudioRetune_hook, UT_AudioStart_hook, UT_ReportAudioEvent_hook y
// Alex-1.0.1: los dos bloqueos 0x22 SI se instalan (UT_ReportAudioEvent_hook
// y UT_FrontendAddAudioEvent_hook, con su trago de 0x22 solo con Alex
// detectado y en la 12): Alex solo los bloquea cuando su mixtape ya esta
// activo y la 0x22 que dispara al entrar a la 12 se escapaba (estatica).
// Los demas hooks de Alex (StartRadio/RetuneRadio/AudioStart/AudioRetune)
// siguen SIN instalarse: esos los tiene Alex.
// v1.9.3 (Claude): StopRadio (se declara aqui para usarlo tambien en el hook de StartRadio)
// StopRadio: _ZN20CAERadioTrackManager9StopRadioEP21tVehicleAudioSettingsh
// (this, tVehicleAudioSettings*, unsigned char); SAUserTracks lo llama (0, 0).
// (StopRadioTrackFn y ut_stopRadio se declaran arriba, antes de UT_DiagTick: el redirect del diag los usa.)
static void UT_StartRadio_hook(void* trackMgr, signed char station, signed char a2, float a3, unsigned char a4) {
    if (!ut_origStartRadio) return;
    if (station == 12) {
        if (UT_VehicleBlocked()) {
            Log("UT: vehiculo sin radio (modelo %d, radioNum %d radioType %d): 12 -> Radio Off", UT_BlockedModel(), UT_VehicleRadioNum(), UT_VehicleRadioType());
            g_current = 13;
            ut_origStartRadio(trackMgr, 13, a2, a3, a4);
            return;
        }
        g_current = 12;
        if (ut_stopRadio) {
            ut_stopRadio(trackMgr, nullptr, 0);
            Log("UT: StopRadio antes de la nativa 12 (venia de otra emisora)");
        }
        Log("UT: 12 -> nativa 12 (Mixtape de Alex; sin reproductor propio)");
        ut_origStartRadio(trackMgr, 12, a2, a3, a4);
        return;
    }
    g_current = station;
    ut_origStartRadio(trackMgr, station, a2, a3, a4);
}


// ---- hook de RetuneRadio (como SAUserTracks de Alex) ----
// El juego cambia de emisora con RetuneRadio (no con StartRadio) cuando se
// usa la radio original (sus propios controles, el menu de pausa). Sin este
// hook, la estatica del cambio se quedaba sonando junto a la musica. En la
// 12: StopRadio original (corta la emisora anterior, sin estatica) y luego
// StartRadio original con 13 (Radio Off, silencio; la 12 SI suena, v1.9.2).
// En otra emisora: se para el reproductor y se deja pasar el RetuneRadio
// original.
static RetuneFn ut_origRetuneRadio = nullptr;

// v1.9.5 (Daniel): la radio del juego tambien puede cambiar por
// CAudioEngine::RetuneRadio (no solo por CAERadioTrackManager::RetuneRadio).
// El log de la 1.9.4 mostro el hook del TrackManager instalado pero nunca
// disparo en un cambio a la 12: el doble audio por la radio del juego viene
// por esta otra via. Misma logica que el hook del TrackManager, pero `self`
// es el AudioEngine: StopRadio/StartRadio se llaman sobre g_trackManager.
// Devuelve la emisora (signed char); si en realidad devuelve void, devolver
// la emisora es inocuo (el que llama la ignora o la usa como emisora).
typedef signed char (*AudioRetuneFn)(void*, signed char);
static AudioRetuneFn ut_origAudioRetune = nullptr;
// v1.9.28: redirige la reaplicacion del menu a la emisora de la rueda.
// AudioScreen::C2Ev llama StartRadio/RetuneRadio con la emisora guardada
// (MS+0x240, que se revierte al valor del archivo de ajustes) justo al abrir
// el dial. Un tap humano en el dial tarda mas de 1 s, asi que la ventana de
// 1 s desde que se abrio el dial distingue la reaplicacion del tap.
static signed char UT_RedirectReapply(signed char station) {
    // v1.9.49 (tester, Daniel): el reapply del menu se comia los toques del
    // usuario. Antes se usaba una ventana de 1000 ms + tope de 2: cuando el
    // dial abria ya sincronizado (MS+0x240 == g_current), el reapply C2Ev
    // era no-op y el contador quedaba en 0, asi que las primeras 1-2 flechas
    // del usuario se redirigian a g_current (la emisora anterior) y
    // UT_DiagTick reescribia MS+0x240 a g_current cada cuadro: el dial
    // volvia a mostrar la anterior, habia que pulsar dos veces desde Radio
    // Off, y el Radio Off no paraba la musica. Ahora solo se redirige el
    // reapply de verdad: el que corre DENTRO del ctor de AudioScreen
    // (C2Ev lee MS+0x240 y llama a RetuneRadio/StartRadio al construirse).
    // Un RetuneRadio fuera del ctor es un toque del usuario y pasa siempre.
    if (ut_inAudioMenu && ut_inAudioScreenCtor && g_current >= 1 && g_current <= 13 && station != g_current) {
        Log("UT: reaplicacion del menu (%d): redirigiendo a %d (rueda)", (int)station, g_current);
        return (signed char)g_current;
    }
    return station;
}

static signed char UT_AudioRetune_hook(void* self, signed char station) {
    (void)self;
    ut_lastRetuneAt = std::chrono::steady_clock::now();
    if (!ut_inAudioScreenCtor) ut_lastUserPressAt = std::chrono::steady_clock::now();
    if (ut_loadingActive && *ut_loadingActive) {
        if (ut_origAudioRetune) return ut_origAudioRetune(self, station);
        return station;
    }
    station = UT_RedirectReapply(station);
    if (station == 12) {
        if (UT_VehicleBlocked()) {
            g_current = 13;
            if (ut_origStartRadio && g_trackManager) ut_origStartRadio(g_trackManager, 13, 0, 1.0f, 0);
            return 13;
        }
        g_current = 12;
        if (ut_stopRadio && g_trackManager) ut_stopRadio(g_trackManager, nullptr, 0);
        Log("UT: 12 por AudioEngine::RetuneRadio (StopRadio + StartRadio 12)");
        if (ut_origStartRadio && g_trackManager) ut_origStartRadio(g_trackManager, 12, 0, 1.0f, 0);
        return 12;
    }
    g_current = station;
    if (ut_stopRadio && g_trackManager) ut_stopRadio(g_trackManager, nullptr, 0);
    if (ut_origAudioRetune) return ut_origAudioRetune(self, station);
    return station;
}


// v1.9.6 (Daniel): la radio del juego tambien puede cambiar por
// CAudioEngine::StartRadio (no solo por RetuneRadio). Ninguno de los dos
// hooks de RetuneRadio disparo en el log de la 1.9.5, asi que esta es la via
// que queda. Misma logica que el hook de StartRadio del TrackManager.
// StartRadioAudioFn: void (self, signed char, signed char).
typedef void (*AudioStartFn)(void*, signed char, signed char);
static AudioStartFn ut_origAudioStart = nullptr;
static void UT_AudioStart_hook(void* self, signed char station, signed char a2) {
    if (ut_loadingActive && *ut_loadingActive) {
        if (ut_origAudioStart) ut_origAudioStart(self, station, a2);
        return;
    }
    station = UT_RedirectReapply(station);
    if (station == 12) {
        if (UT_VehicleBlocked()) {
            Log("UT: vehiculo sin radio (modelo %d, radioNum %d radioType %d): 12 -> Radio Off", UT_BlockedModel(), UT_VehicleRadioNum(), UT_VehicleRadioType());
            g_current = 13;
            if (ut_origStartRadio && g_trackManager) ut_origStartRadio(g_trackManager, 13, 0, 1.0f, 0);
            return;
        }
        g_current = 12;
        if (ut_stopRadio && g_trackManager) {
            ut_stopRadio(g_trackManager, nullptr, 0);
            Log("UT: StopRadio antes de la nativa 12 (venia de otra emisora)");
        }
        Log("UT: 12 por AudioEngine::StartRadio (StopRadio + StartRadio 12)");
        if (ut_origStartRadio && g_trackManager) ut_origStartRadio(g_trackManager, 12, 0, 1.0f, 0);
        return;
    }
    g_current = station;
    if (ut_origAudioStart) ut_origAudioStart(self, station, a2);
}


static signed char UT_RetuneRadio_hook(void* trackMgr, signed char station) {
    ut_lastRetuneAt = std::chrono::steady_clock::now();
    if (!ut_inAudioScreenCtor) ut_lastUserPressAt = std::chrono::steady_clock::now();
    if (!ut_origRetuneRadio) return 0;
    station = UT_RedirectReapply(station);
    if (station == 12) {
        if (UT_VehicleBlocked()) {
            g_current = 13;
            return ut_origRetuneRadio(trackMgr, 13);
        }
        g_current = 12;
        if (ut_stopRadio) ut_stopRadio(trackMgr, nullptr, 0);
        Log("UT: 12 por RetuneRadio (StopRadio + StartRadio 12)");
        if (ut_origStartRadio) ut_origStartRadio(trackMgr, 12, 0, 1.0f, 0);
        return 12;
    }
    g_current = station;
    if (ut_stopRadio) ut_stopRadio(trackMgr, nullptr, 0);
    return ut_origRetuneRadio(trackMgr, station);
}


// ---- bloquear la estatica de cambio de emisora (como SAUserTracks) ----
// SAUserTracks bloquea el evento de audio 0x22 (estatica de sintonia) mientras
// el mixtape esta activo: "blocking native retune static (0x22) while mixtape
// active". Sin esto, la estatica suena JUNTO a la musica y se oye como doble
// audio, sobre todo al cambiar con la radio original del juego. Por eso la
// 1.9.0 sonaba doble aunque la nativa estaba en 12: NO era la emisora
// anterior, era la estatica 0x22. Se engancha ReportFrontendAudioEvent
// (_ZN12CAudioEngine24ReportFrontendAudioEventEiff) y se salta el evento
// 0x22 mientras suena el reproductor; los demas eventos pasan igual.
typedef void (*ReportAudioEventFn)(void*, int, float, float);
// v1.9.11: declaraciones adelantadas (UT_LibBase/UT_Patch32 se definen
// mas abajo; sin esto el compilador falla por orden de declaracion).
static uintptr_t UT_LibBase(const char* libName);
static bool UT_Patch32(uintptr_t addr, uint32_t expected, uint32_t replacement, const char* name);
static bool UT_WritePtr64(uintptr_t addr, uintptr_t value, const char* name);  // v1.9.48

// v1.9.20 (Daniel): volcado hex para encontrar la variable de EMISORA.
// El log de la 1.9.19 probo que EMISORA NO lee los getters ni mgr+0xAD/0xE9:
// en CSR (8) todo decia 8 (audio=8 track=8 rueda=8) y EMISORA mostraba
// K-DST (3, la ultima elegida EN EL MENU). La emisora del menu vive en otra
// variable (ajustes/frontend). Este volcado la busca: se vuelcan
// RadioSelection, TrackManager, AudioEngine y FrontEndMenuManager al abrir
// el dial; comparando dos aperturas (p. ej. en 8 y en 7) el byte que se
// queda en 3 es la del menu y el que cambia es la real.
// v1.9.22/1.9.23: escribe la emisora real en AudioEngine+0x149 (la
// variable que muestra EMISORA). Solo registra cuando cambia.
// v1.9.45: la emisora GUARDADA (gta_sa.set). Las capturas de la 1.9.44
// muestran el cuadro del icono congelado en K-DST (3) aunque MS+0x240 sea
// 11 en RAM al dibujar: el resaltado se fija desde la emisora guardada en
// el archivo, no desde el valor en vivo. El archivo es "gta_sa.set"
// (cadena en libGTASA+0x73b394): 4 bytes de conteo (37) + 37 ints; el
// elemento 14 (EMISORA) es el int 14, en el offset 4+14*4 = 60.
// Escribir g_current ahi hace que lo guardado coincida con la rueda.
// Solo se escribe si el archivo tiene el formato esperado (152 bytes y
// conteo 37) y el valor cambio; si no, no se toca nada.
static void UT_UpdateSavedStation(int station) {
    if (station < 1 || station > 13) return;
    static int s_lastSaved = -1;
    if (s_lastSaved == station) return;
    // Alex-1.0.4: diagnostico (una vez por sesion). En el log 1.0.3 NO hay
    // ninguna linea "emisora guardada": o el archivo ya decia la emisora
    // (entonces el disco NO es la fuente de la reaplicacion a 13) o no se
    // pudo abrir/escribir (y el disco podria seguir en 13 y ser la fuente).
    // Sin este log no se puede distinguir; la escritura en si no cambia.
    static bool s_savedWarned = false;
    const char* dirs[2] = { nullptr, nullptr };
    std::string d0 = g_gameDataDir + "/gta_sa.set";
    std::string d1 = g_gameFilesDir + "/gta_sa.set";
    dirs[0] = d0.c_str(); dirs[1] = d1.c_str();
    long firstSz = -1; int firstCount = -1;
    for (int i = 0; i < 2; i++) {
        FILE* f = fopen(dirs[i], "r+b");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        if (firstSz < 0) firstSz = sz;
        if (sz != 152) { fclose(f); continue; }
        int count = 0;
        fseek(f, 0, SEEK_SET);
        if (fread(&count, 4, 1, f) != 1 || count != 37) { if (firstCount < 0) firstCount = count; fclose(f); continue; }
        int cur = 0;
        fseek(f, 60, SEEK_SET);
        if (fread(&cur, 4, 1, f) != 1) { fclose(f); continue; }
        if (cur != station) {
            fseek(f, 60, SEEK_SET);
            fwrite(&station, 4, 1, f);
            Log("UT: emisora guardada %d -> %d (gta_sa.set, %s)", cur, station, dirs[i]);
        }
        fclose(f);
        s_lastSaved = station;
        return;
    }
    if (!s_savedWarned) {
        s_savedWarned = true;
        Log("UT: gta_sa.set NO actualizado (tamano=%ld count=%d): la emisora guardada en disco puede no coincidir con la rueda", firstSz, firstCount);
    }
}

static void UT_SyncEmisora(int station) {
    // v1.9.27: RE de libGTASA.so (FrontEndMenuManager-0x35-RE.md). Hay DOS variables:
    // (1) FrontEndMenuManager+0x35 (byte, m_nRadioStation): lista del dial, fila EMISORA,
    //     partida guardada. (2) MobileSettings::settings+0x240 (int): lo que
    //     AudioScreen::C2Ev reaplica con RetuneRadio al abrir opciones de sonido; el tap
    //     en el dial escribe ESTA, no +0x35. Escribir solo una no basta: hay que escribir
    //     las dos. AudioEngine+0x149 NO era nada (valor aleatorio 0..3 de inicializacion).
    if (station < 1 || station > 13) return;
    // v1.9.32: preferir g_menuManager (ya resuelto con ResolveMenuManager en
    // VHudRadio.cpp); ut_menuManager queda como respaldo.
    void* mmObj = g_menuManager ? g_menuManager : ut_menuManager;
    if (mmObj) {
        unsigned char* mm = (unsigned char*)mmObj;
        unsigned char old = mm[0x35];
        if (old != (unsigned char)station) {
            mm[0x35] = (unsigned char)station;
            Log("UT: EMISORA sincronizada %d -> %d (FrontEndMenuManager+0x35)", (int)old, station);
        }
    }
    if (ut_mobileSettings) {
        int* ms = (int*)((char*)ut_mobileSettings + 0x240);
        int old = *ms;
        if (old != station) {
            *ms = station;
            Log("UT: EMISORA sincronizada %d -> %d (MobileSettings+0x240)", old, station);
        }
        // v1.9.28: escribir TAMBIEN el valor por defecto del elemento 14
        // (MS+0x244, elemento+0x14). SetDefault y LoadFromFile restauran +0x10
        // desde +0x14 (o desde el archivo); si +0x244 sigue en 5, la
        // reaplicacion vuelve a 5.
        int* msDef = (int*)((char*)ut_mobileSettings + 0x244);
        if (*msDef != station) {
            int oldDef = *msDef;
            *msDef = station;
            Log("UT: EMISORA por defecto %d -> %d (MobileSettings+0x244)", oldDef, station);
        }
    }
    // v1.9.46: escribir tambien en el settings REAL (GOT) si difiere.
    if (ut_mobileSettingsReal && ut_mobileSettingsReal != ut_mobileSettings) {
        *(int*)((char*)ut_mobileSettingsReal + 0x240) = station;
        *(int*)((char*)ut_mobileSettingsReal + 0x244) = station;
    }
    // v1.9.45: actualizar tambien la emisora GUARDADA en gta_sa.set.
    UT_UpdateSavedStation(station);
}

static void UT_DumpHex(const char* tag, const void* ptr, size_t n) {
    if (!ptr) { Log("UT: dump %s: NULL", tag); return; }
    const unsigned char* b = (const unsigned char*)ptr;
    for (size_t off = 0; off < n; off += 16) {
        char line[96]; int w = 0;
        w += snprintf(line + w, sizeof(line) - (size_t)w, "UT: dump %s +%02zx:", tag, off);
        for (size_t i = 0; i < 16 && off + i < n; i++)
            w += snprintf(line + w, sizeof(line) - (size_t)w, " %02x", b[off + i]);
        Log("%s", line);
    }
}

// v1.9.11 (Alex 1.8.4, RE2): silenciar la musica nativa de la 12.
// CAEAudioHardware::StartTrackPlayback es lo que EMPIEZA la pista nativa
// (PlayTrack solo la encola). Con User Tracks sonando y las puertas del
// juego despejadas, tragar la llamada = la nativa nunca suena. Si no es
// User Tracks o alguna puerta esta puesta, pasar al original.
// Alex-1.0.0: sin hooks StartTrackPlayback/PlayTrack: la nativa 12 NO se silencia aqui, es Alex quien la activa (y quien la silencia).

// v1.9.11 (Alex 1.8.4, RE2): ctor de RadioSelection para el menu Mixtape sin crash.
// El juego dibuja el icono de la emisora 12 desde RadioSelection+0x80; si
// es NULL (el juego no tiene emisora 12), Render crashea. Asignar la
// textura radio_TPLAYER ahi (con refcount+1) y SOLO DESPUES los 2 parches
// del menu. Si GetTexture falla, ni se intentan los parches.
typedef void* (*GetTextureFn)(const char*);
static GetTextureFn ut_getTexture = nullptr;
typedef void (*RadioSelectionCtorFn)(void*);
static RadioSelectionCtorFn ut_origRadioSelectionCtor = nullptr;
// Alex-1.0.0: ut_menuPatchesDone ya no existe (los parches del menu los aplica Alex).
// v1.9.35: SettingSelection::Render — la fila EMISORA lee MS+0x240 EN VIVO
// en cada dibujado (RE: ldr w11, [x10, #0x10] en 0x361d38; x10 = settings +
// indice*40; para EMISORA indice 14 -> MS+0x240). El simbolo NO esta en
// .dynsym (solo .symtab), asi que se engancha por direccion (base+0x361c3c).
// Antes de dibujar la fila EMISORA (indice 14 en this+0x10) se escribe
// MS+0x240/MS+0x244 = g_current, asi Render lee la emisora de la rueda.
struct UT_CVector2D { float x, y; };
typedef void (*SettingRenderFn)(void*, void*, UT_CVector2D, UT_CVector2D, float);
static SettingRenderFn ut_origSettingRender = nullptr;
// v1.9.42: RadioSelection::Render — el ICONO del dial se resalta leyendo
// MS+0x240 en vivo (0x363ea4: w20 = MS+0x240 - 1, se compara con el indice
// del icono en el bucle). El texto ya se arreglo en 1.9.41, pero el icono
// se dibuja ANTES que la fila EMISORA en el mismo cuadro, asi que si el
// reapply del menu dejo MS+0x240 en la emisora vieja, el icono sale mal
// aunque el texto salga bien. Escribir MS+0x240/MS+0x244 = g_current antes
// de cada RadioSelection::Render lo deja correcto para el icono tambien.
typedef void (*RadioSelRenderFn)(void*, void*, UT_CVector2D, UT_CVector2D, float);
static RadioSelRenderFn ut_origRadioSelRender = nullptr;
// v1.9.44: SelectScreen::Render — el menu (AudioScreen) se dibuja via
// SelectScreen::Render (0x35bf40), que llama a SettingSelection::Render
// (filas) y a RadioSelection::Render (tira de iconos). CMenuManager::
// DrawFrontEnd NO esta en ese camino (su hook nunca corre: 0 lineas en
// 1.9.43). La tira se dibuja ANTES que la fila EMISORA, asi que el hook de
// SettingSelection escribe MS+0x240 demasiado tarde para el icono. Escribir
// aqui, al inicio de SelectScreen::Render, deja el valor correcto para TODOS
// los widgets del menu en el mismo cuadro.
typedef void (*SelectRenderFn)(void*, int);
static SelectRenderFn ut_origSelectRender = nullptr;
static void UT_SelectRender_hook(void* self, int mode) {
    UT_WriteMS240(g_current);
    if (ut_origSelectRender) ut_origSelectRender(self, mode);
}

static void UT_RadioSelRender_hook(void* self, void* screen, UT_CVector2D a, UT_CVector2D b, float c) {
    // v1.9.44: una sola linea para confirmar si este hook corre y que lee.
    static bool s_rsrLogged = false;
    if (!s_rsrLogged) {
        s_rsrLogged = true;
        int ms = ut_mobileSettings ? *(int*)((char*)ut_mobileSettings + 0x240) : -1;
        Log("UT: RadioSelection::Render corre (rueda=%d MS+0x240=%d)", g_current, ms);
    }
    UT_WriteMS240(g_current);
    if (ut_origRadioSelRender) ut_origRadioSelRender(self, screen, a, b, c);
}

static void UT_SettingRender_hook(void* self, void* screen, UT_CVector2D a, UT_CVector2D b, float c) {
    // v1.9.36: escritura INCONDICIONAL — la 1.9.35 solo escribia si
    // this+0x10 == 14, pero el texto seguia mal; o el indice no es 14, o el
    // hook no ve la fila EMISORA. MS+0x240 siempre debe ser g_current, asi
    // que escribirlo en cada fila es correcto y quita esa dependencia.
    // (Una sola linea de confirmacion la primera vez que corre, no un volcado.)
    static bool s_srLogged = false;
    if (!s_srLogged) {
        s_srLogged = true;
        int idx = self ? *(int*)((char*)self + 0x10) : -1;
        Log("UT: SettingSelection::Render activo (primera fila idx=%d, rueda=%d)", idx, g_current);
    }
    UT_WriteMS240(g_current);
    // v1.9.41: la 1.9.40 tampoco disparo porque la condicion !ut_inAudioMenu
    // es falsa todo el tiempo que existe la pantalla de sonido (el ctor de
    // RadioSelection corre al construirse, no solo al abrir el dial). Ahora
    // el redirect se decide AQUI: solo mientras se dibuja la fila EMISORA
    // (idx 14) CText::Get redirige a la clave de la rueda; el dial y el HUD
    // quedan intactos porque no pasan por este Render.
    int idx = self ? *(int*)((char*)self + 0x10) : -1;
    bool isEmisora = (idx == 14);
    if (isEmisora) ut_renderingEmisora = true;
    if (ut_origSettingRender) ut_origSettingRender(self, screen, a, b, c);
    if (isEmisora) ut_renderingEmisora = false;
}

// v1.9.32: constructor de AudioScreen — la pantalla de opciones de sonido
// construye los SettingSelection (incl. la fila EMISORA) copiando el valor
// de MS+0x240/mm[0x35]; sincronizar ANTES del ctor original para que la
// fila nazca ya con la emisora de la rueda (la 1.9.31 escribia MS+0x240
// cada cuadro en DrawFrontEnd, pero la fila ya tenia la copia vieja).
typedef void (*AudioScreenCtorFn)(void*);
static AudioScreenCtorFn ut_origAudioScreenCtor = nullptr;
// v1.9.33: validador de punteros para el diagnostico de AudioScreen
// (rangos observados en los volcados: libGTASA 0x70..0x72, heap 0xb4).
static bool UT_IsReadablePtr(uintptr_t p) {
    if (p < 0x100000000ULL || (p & 3) != 0) return false;
    uintptr_t top = (p >> 40) & 0xFF;
    return (top == 0x70 || top == 0x71 || top == 0x72 || top == 0xb4);
}

static void UT_AudioScreenCtor_hook(void* self) {
    if (g_current >= 1 && g_current <= 13) UT_SyncEmisora(g_current);
    ut_inAudioScreenCtor = true;  // v1.9.49: el reapply C2Ev corre dentro del ctor
    if (ut_origAudioScreenCtor) ut_origAudioScreenCtor(self);
    ut_inAudioScreenCtor = false;
    // Post-ctor: por si C2Ev reseteo los valores durante la construccion.
    if (g_current >= 1 && g_current <= 13) UT_SyncEmisora(g_current);
    // Diagnostico + auto-fix (Gemini, via Daniel): la fila EMISORA guarda su
    // indice en un SettingSelection al que apunta AudioScreen. v1.9.33 tenia
    // un error: solo escaneaba si MS+0x240 (stale) != g_current, pero la rueda
    // ya lo sincroniza antes de abrir opciones, asi que el escaneo nunca corrio.
    // Ahora se escanea SIEMPRE que se construye AudioScreen, y el auto-fix
    // escribe solo si el objeto coincide con la firma EMISORA (indice en
    // +0x10 valido y distinto de la rueda, min +0x18 = 1, max +0x1c = 12).
    if (self && g_current >= 1 && g_current <= 13) {
        unsigned char buf[0x100];
        size_t got = UT_SafeRead(self, buf, sizeof(buf));
        uintptr_t* words = (uintptr_t*)buf;
        for (size_t i = 0; i < got / 8; i++) {
            uintptr_t p = words[i];
            if (!UT_IsReadablePtr(p)) continue;
            int vals[8] = {0, 0, 0, 0, 0, 0, 0, 0};
            size_t got2 = UT_SafeRead((const void*)p, (unsigned char*)vals, sizeof(vals));
            if (got2 < sizeof(int)) continue;
            int n = (int)(got2 / sizeof(int));
            Log("UT: AudioScreen+0x%02x -> 0x%lx [%d, %d, %d, %d, %d, %d, %d, %d]",
                (int)(i * 8), (unsigned long)p,
                n > 0 ? vals[0] : -1, n > 1 ? vals[1] : -1, n > 2 ? vals[2] : -1,
                n > 3 ? vals[3] : -1, n > 4 ? vals[4] : -1, n > 5 ? vals[5] : -1,
                n > 6 ? vals[6] : -1, n > 7 ? vals[7] : -1);
            // v1.9.35: SIN auto-fix — el RE de SettingSelection::Render probo
            // que +0x10 del SettingSelection es el INDICE del elemento (14
            // para EMISORA), no la emisora; escribir ahi corromperia la fila.
            // El diagnostico (log de arriba) se conserva, es inofensivo.
        }
    }
}

// v1.9.48 (Daniel): la fila EMISORA mostraba "13" con Radio Off porque su
// lista de nombres solo llega a la 12 (max=12) y la 13 quedaba fuera de
// rango: SettingSelection::Render retorna sin llamar a CText::Get
// (0x361d54 cmp w11, w12; b.gt 0x361e50). Arreglo (verificado en
// libGTASA.so): (1) subir el max de esa fila de 12 a 13 (en los dos
// objetos de ajustes) y (2) copiar la entrada de nombres de la 12 a la 13,
// porque la 13 hoy es una cadena vacía (solo subir el max la dejaría en
// blanco). Con eso la fila lee la clave y el redirect de CText::Get la
// convierte a FEA_NON -> "RADIO OFF". La 12 sigue mostrando
// "CANCIONES DEL USUARIO" como ahora.
static void UT_FixEmisora13() {
    // (1) max 12 -> 13 en los dos objetos de ajustes (elemento 14 +0x1c = MS+0x24c).
    if (ut_mobileSettings) {
        int* mx = (int*)((char*)ut_mobileSettings + 0x24c);
        if (*mx == 12) { *mx = 13; Log("UT: EMISORA max 12 -> 13 (GetSym)"); }
    }
    if (ut_mobileSettingsReal && ut_mobileSettingsReal != ut_mobileSettings) {
        int curReal = *(int*)((char*)ut_mobileSettingsReal + 0x240);
        if (curReal >= 0 && curReal <= 13) {
            int* mx = (int*)((char*)ut_mobileSettingsReal + 0x24c);
            if (*mx == 12) { *mx = 13; Log("UT: EMISORA max 12 -> 13 (GOT)"); }
        }
    }
    // (2) copiar la entrada de nombres de la 12 a la 13.
    void* ms = ut_mobileSettingsReal ? ut_mobileSettingsReal : ut_mobileSettings;
    if (!ms) return;
    uintptr_t* arr = *(uintptr_t**)((char*)ms + 0x238);  // elemento 14 +0x08
    if (!arr) { Log("UT: EMISORA nombres: sin arreglo"); return; }
    const char* k11 = (const char*)arr[11];  // emisora 12
    const char* k12 = (const char*)arr[12];  // emisora 13
    if (!k11 || !k11[0]) { Log("UT: EMISORA nombres: entrada 12 vacia, no se copia"); return; }
    if (k12 && k12[0]) { Log("UT: EMISORA nombres: entrada 13 ya tiene texto, no se copia"); return; }
    UT_WritePtr64((uintptr_t)&arr[12], (uintptr_t)k11, "EMISORA nombre 13");
}

static void UT_RadioSelectionCtor_hook(void* self) {
    // Alex-1.0.0: version LIGERA. Alex ya asigna radio_TPLAYER en
    // RadioSelection+0x80 y ya aplica los 2 parches del menu en su propio
    // ctor: aqui NO se toca ni la textura ni los parches. Solo: orig
    // primero, sincronia de EMISORA, ut_inAudioMenu, FixEmisora13 y la
    // sincronia del dial (bloque de abajo).
    if (g_current >= 1 && g_current <= 13) UT_SyncEmisora(g_current);
    if (ut_origRadioSelectionCtor) ut_origRadioSelectionCtor(self);  // ctor original primero
    if (!self) return;
    ut_diagRedirects = 0;  // v1.9.25: nuevo dial, contador de redirecciones a cero
    ut_diagTicksSinceOpen = 0;  // Alex-1.0.4: la ventana del redirect se mide en cuadros desde aqui
    ut_dialOpenedAt = std::chrono::steady_clock::now();  // v1.9.26: marca de apertura del dial
    UT_DumpAll("dial_abierto", self);  // v1.9.24: antes de tocar nada
    ut_inAudioMenu = true;  // v1.9.12: el menu de seleccion de radio existe (preview posible)
    UT_FixEmisora13();  // v1.9.48: max 12->13 + nombre de la 13 (Radio Off)
    // v1.9.17 (Daniel): sincronizar el dial con la emisora real. Al entrar
    // a opciones de sonido estando en otra emisora (p. ej. CSR 8), el dial
    // se quedaba en User Track (12) en vez de CSR. Si el reproductor no
    // esta activo y la emisora real no es la 12 pero el juego cree que es
    // la 12, se resincroniza con StartRadio a la emisora real.
    {
        // v1.9.19: el getter del AudioEngine va atrasado (devuelve la emisora
        // anterior); se lee PRIMERO el del TrackManager, que es el que
        // actualizan los hooks. Se registran ambos para confirmar si difieren.
        int cur = -1, curAudio = -1, curTrack = -1;
        if (g_getStationAudio && g_audioEngine) curAudio = (int)g_getStationAudio(g_audioEngine);
        if (g_getStationTrack && g_trackManager) curTrack = (int)g_getStationTrack(g_trackManager);
        cur = (curTrack >= 1 && curTrack <= 13) ? curTrack : curAudio;
        Log("UT: dial abierto (juego=%d audio=%d track=%d rueda=%d)", cur, curAudio, curTrack, g_current);
        if (g_current >= 1 && g_current <= 13 && g_current != 12 && cur == 12 &&
            ut_origStartRadio && g_trackManager) {
            Log("UT: dial resincronizado a %d (el juego creia que era 12)", g_current);
            ut_origStartRadio(g_trackManager, (signed char)g_current, 0, 1.0f, 0);
        }
        // v1.9.18 (Daniel): el dial mostraba la emisora ANTERIOR elegida en
        // el menu, no la del auto. El dial lee la emisora "preview"
        // (mgr+0xAD) y esa no se actualiza al cambiar con la rueda (la rueda
        // usa StartRadio, que actualiza la emisora actual pero no el
        // preview del dial). Al abrir el dial se sincroniza el preview (y
        // 0xE9) con la emisora real (la del getter), para que el dial
        // resalte la que suena y no la anterior del menu.
        if (g_trackManager && cur >= 1 && cur <= 13) {
            unsigned char* m = (unsigned char*)g_trackManager;
            if (m[0xAD] != (unsigned char)cur || m[0xE9] != (unsigned char)cur) {
                Log("UT: dial preview sincronizado %d -> %d", (int)m[0xAD], cur);
                m[0xAD] = (unsigned char)cur;
                m[0xE9] = (unsigned char)cur;
            }
        }
        // v1.9.22 (Daniel): EMISORA SINCRONIZADA. El volcado de la 1.9.21
        // con 3 aperturas (8, 7, 8) probo que AudioEngine+0x149 es la
        // variable del menu: es el UNICO byte constante = 3 (K-DST, la que
        // mostraba EMISORA) en los 4 objetos volcados, mientras la real
        // cambiaba 8->7->8. No esta en RadioSelection, TrackManager ni
        // FrontEndMenuManager. Al abrir el dial se escribe la emisora real
        // (cur, del TrackManager) ahi, para que EMISORA muestre la que
        // suena y no la ultima elegida en el menu. Se quita el volcado
        // (era solo diagnostico) y se registra la escritura.
        // v1.9.23: tambien se sincroniza al cambiar con la rueda
        // (DoStartRadio llama a UT_SyncEmisora), porque EMISORA se lee al
        // abrir opciones de sonido ANTES de que el ctor del dial corra; si
        // solo se escribe al abrir el dial, la primera vista muestra el
        // valor viejo.
        UT_SyncEmisora(cur);
    }
}

// v1.9.12 (Alex 1.8.4, RE3): destructor de RadioSelection — al cerrar el
// menu se acabo el preview (UT_Frame vuelve a pausar, el juego sigue en pausa).
typedef void (*RadioSelectionDtorFn)(void*);
static RadioSelectionDtorFn ut_origRadioSelectionDtor = nullptr;
static void UT_RadioSelectionDtor_hook(void* self) {
    UT_DumpAll("dial_cierra_antes", self);  // v1.9.24
    ut_inAudioMenu = false;
    if (ut_origRadioSelectionDtor) ut_origRadioSelectionDtor(self);
    UT_DumpAll("dial_cierra_despues", nullptr);  // v1.9.24: sin leer el dial (ya destruido)
    ut_diagWatch = 90;  // v1.9.24: vigilar ~90 cuadros si el juego reaplica otra emisora
}

// v1.9.12 (Alex 1.8.4, RE3): CKeyGen::GetUppercaseKey — el nombre EMISORA.
// El juego busca la clave "FEA_NON" (Radio Off) para la emisora 12; con
// Mixtape sonando, devolver el hash de "FEA_MP3" (0x9109b7c1, JAMCRC
// verificado) para que muestre el nombre propio del juego para User Tracks
// en lugar de "RADIO OFF". "SAMP_AUDIO_HINT" se redirige a 0x93516cf0
// (valor de Alex, hash no identificado; se copia tal cual).
typedef uint32_t (*GetUppercaseKeyFn)(const char*);
static GetUppercaseKeyFn ut_origGetUppercaseKey = nullptr;
// v1.9.38: ARREGLO POR TEXTO (desensamblado de libGTASA.so, verificado).
// Las emisoras se nombran con claves GXT: 1..11 -> "FEA_R0".."FEA_R10"
// (base 0: la emisora N usa FEA_R{N-1}; el juego hace snprintf("FEA_R%d",
// emisora-1) en 0x47f1a4/0x47f234/0x47f29c), 12 -> "FEA_MP3", 13 -> "FEA_NON".
// La fila EMISORA no se arregla escribiendo MS+0x240 (la 1.9.37 lo probo:
// el valor ya era correcto al dibujar y el texto seguia mal), asi que se
// redirige la CLAVE que pide el juego a la clave de la emisora de la rueda.
// Solo mientras las opciones de sonido estan abiertas (pausa y sin dial):
// el HUD no esta en pausa y el dial tiene ut_inAudioMenu=1, asi que no se tocan.
static const char* UT_FEAKeyForStation(int st) {
    static const char* k[14] = { nullptr,
        "FEA_R0", "FEA_R1", "FEA_R2", "FEA_R3", "FEA_R4", "FEA_R5",
        "FEA_R6", "FEA_R7", "FEA_R8", "FEA_R9", "FEA_R10",
        "FEA_MP3", "FEA_NON" };
    if (st < 1 || st > 13) return nullptr;
    return k[st];
}
static bool UT_IsStationKey(const char* key) {
    // Solo FEA_R0..FEA_R10 (FEA_R + digitos): FEA_RPK/FEA_RSS son otras
    // opciones del menu y NO se tocan.
    if (strncmp(key, "FEA_R", 5) == 0) {
        const char* p = key + 5;
        if (*p < '0' || *p > '9') return false;
        if (p[1] == '\0') return true;                    // FEA_R0..FEA_R9
        if (p[1] == '0' && p[2] == '\0') return true;     // FEA_R10
        return false;
    }
    if (strcmp(key, "FEA_MP3") == 0) return true;
    if (strcmp(key, "FEA_NON") == 0) return true;
    return false;
}
static uint32_t UT_GetUppercaseKey_hook(const char* key) {
    if (key) {
        // v1.9.39: la 1.9.38 no disparo NUNCA (0 lineas [texto]) porque la
        // condicion usaba g_paused, un valor cacheado que se actualiza en el
        // cuadro siguiente: cuando la pantalla de sonido se construye y
        // resuelve el nombre, g_paused aun vale false. Se lee la pausa EN
        // VIVO (m_UserPause/m_CodePause) para que el redirect este activo
        // desde el primer cuadro.
        bool pausedLive = (g_userPause && *g_userPause) || (g_codePause && *g_codePause);
        if (pausedLive && !ut_inAudioMenu && g_current >= 1 && g_current <= 13 && UT_IsStationKey(key)) {
            const char* target = UT_FEAKeyForStation(g_current);
            if (target && strcmp(key, target) != 0 && ut_origGetUppercaseKey) {
                // v1.9.49: un log por emisora (max 13 lineas): antes el tope
                // de 20 se gastaba con la 12 y la 13 ya no salia en el log.
                static bool loggedFor[14] = {false};
                if (g_current >= 1 && g_current <= 13 && !loggedFor[g_current]) {
                    loggedFor[g_current] = true;
                    Log("UT: [texto] EMISORA \"%s\" -> \"%s\" (rueda=%d)", key, target, g_current);
                }
                return ut_origGetUppercaseKey(target);
            }
        }
        if (strcmp(key, "FEA_MP3") == 0) return 0x9109b7c1;  // identidad (JAMCRC de FEA_MP3)
        if (strcmp(key, "SAMP_AUDIO_HINT") == 0) return 0x93516cf0;  // hint del menu (valor de Alex)
    }
    if (ut_origGetUppercaseKey) return ut_origGetUppercaseKey(key);
    return 0;
}

// v1.9.40: CText::Get — EL VERDADERO CAMINO DEL NOMBRE EMISORA.
// La 1.9.38/1.9.39 probaron que GetUppercaseKey NUNCA se llama con una
// clave de emisora (0 lineas [texto]): CText::Get NO lo usa. Desensamblado
// de SettingSelection::Render (0x361c3c): la fila lee MS+0x240, calcula
// array[current-min] (elementos de 8 bytes = punteros char*) y llama
// CText::Get(clave) en 0x361d98 (PLT 0x219730 -> _ZN5CText3GetEPKc,
// definida en libGTASA+0x66db9c). Se engancha DIRECTO y se redirige la
// clave a la de la emisora de la rueda mientras las opciones de sonido
// estan abiertas (pausa en vivo y sin dial).
typedef char* (*CTextGetFn)(void*, const char*);
static CTextGetFn ut_origCTextGet = nullptr;
static char* UT_CTextGet_hook(void* self, const char* key) {
    // v1.9.41: el redirect solo mientras SettingSelection::Render dibuja la
    // fila EMISORA (ut_renderingEmisora). Asi no depende de ut_inAudioMenu
    // (falso todo el tiempo que existe la pantalla de sonido) ni de la
    // pausa, y el dial/HUD no se tocan. Si la clave NO es de emisora, se
    // registra una vez para saber que pide realmente la fila.
    if (key && ut_renderingEmisora && g_current >= 1 && g_current <= 13) {
        if (UT_IsStationKey(key)) {
            const char* target = UT_FEAKeyForStation(g_current);
            if (target && strcmp(key, target) != 0 && ut_origCTextGet) {
                // v1.9.49: un log por emisora (max 13 lineas): antes el tope
                // de 20 se gastaba con la 12 y la 13 ya no salia en el log.
                static bool loggedFor[14] = {false};
                if (g_current >= 1 && g_current <= 13 && !loggedFor[g_current]) {
                    loggedFor[g_current] = true;
                    Log("UT: [texto] EMISORA \"%s\" -> \"%s\" (rueda=%d)", key, target, g_current);
                }
                return ut_origCTextGet(self, target);
            }
        } else {
            static int keyLogs = 0;
            if (keyLogs < 3) {
                keyLogs++;
                Log("UT: [texto] EMISORA pide clave NO estacion: \"%s\" (rueda=%d)", key, g_current);
            }
        }
    }
    if (ut_origCTextGet) return ut_origCTextGet(self, key);
    return nullptr;
}

static ReportAudioEventFn ut_origReportAudioEvent = nullptr;
// Alex-1.0.2: la compuerta miraba solo g_current, que ApplyStation pone
// DESPUES de DoStartRadio: durante g_startTrack(12) g_current seguia en 11
// y el trago nunca disparaba (log 1.0.1: cero "0x22 tragado"). ut_mixTarget12
// la pone DoStartRadio ANTES de llamar al juego cuando el destino es 12
// (y la limpia al cambiar a otra emisora); la compuerta es (12 actual O
// destino 12). ut_seen22Count cuenta los 0x22 vistos (diagnostico, tope 10).
// (ut_alexReady y ut_mixTarget12 se declaran arriba, antes de UT_DiagTick: el redirect del diag los usa.)
static int ut_swallow22LoggedFor = -1;
static int ut_seen22Count = 0;
static void UT_ReportAudioEvent_hook(void* engine, int eventId, float a, float b) {
    if (eventId == 0x22) {
        // Alex-1.0.2: diagnostico — los primeros 10 eventos 0x22 por sesion,
        // con el estado de la compuerta, para saber si llegan aqui.
        if (ut_seen22Count < 10) {
            ut_seen22Count++;
            Log("0x22 visto (g_current=%d target12=%d alexReady=%d) -> %s", g_current, ut_mixTarget12 ? 1 : 0, ut_alexReady ? 1 : 0, (ut_alexReady && (g_current == 12 || ut_mixTarget12)) ? "tragado" : "pasa");
        }
        if (ut_alexReady && (g_current == 12 || ut_mixTarget12)) {
            if (ut_swallow22LoggedFor != 12) { ut_swallow22LoggedFor = 12; Log("0x22 tragado (Alex-1.0.2)"); }
            return;  // estatica de sintonia: no suena con la 12 de Alex
        }
    }
    if (g_current != 12) ut_swallow22LoggedFor = -1;
    if (ut_origReportAudioEvent) ut_origReportAudioEvent(engine, eventId, a, b);
}

// v1.9.9 (Alex 1.8.4, HookOf_FrontendAddAudioEvent 0x74b08): SEGUNDO bloqueo
// de la estatica 0x22. El juego tambien dispara la estatica por
// CAEFrontendAudioEntity::AddAudioEvent (la entidad de audio), no solo por
// CAudioEngine::ReportFrontendAudioEvent; nuestro unico bloqueo no la veia
// y por eso seguia la estatica. Misma firma (void, int, float, float) y
// misma logica: tragar 0x22 si suena el reproductor. El flag de reentrancia
// (ut_audioReentrant) es como el 0xa3c30 de Alex: nuestras propias llamadas
// pasarian; nosotros no disparamos eventos, asi que queda en 0.
static bool ut_audioReentrant = false;
static ReportAudioEventFn ut_origFrontendAddAudio = nullptr;
static void UT_FrontendAddAudioEvent_hook(void* entity, int eventId, float a, float b) {
    if (eventId == 0x22) {
        if (ut_seen22Count < 10) {
            ut_seen22Count++;
            Log("0x22 visto (g_current=%d target12=%d alexReady=%d) -> %s", g_current, ut_mixTarget12 ? 1 : 0, ut_alexReady ? 1 : 0, (ut_alexReady && (g_current == 12 || ut_mixTarget12) && !ut_audioReentrant) ? "tragado" : "pasa");
        }
        if (ut_alexReady && (g_current == 12 || ut_mixTarget12) && !ut_audioReentrant) {
            if (ut_swallow22LoggedFor != 12) { ut_swallow22LoggedFor = 12; Log("0x22 tragado (Alex-1.0.2)"); }
            return;  // estatica por la entidad de audio
        }
    }
    if (g_current != 12) ut_swallow22LoggedFor = -1;
    if (ut_origFrontendAddAudio) ut_origFrontendAddAudio(entity, eventId, a, b);
}

// Alex-1.0.2: hook SOLO de diagnostico a CAEAudioHardware::StartTrackPlayback
// (lo que EMPIEZA la pista nativa; PlayTrack solo la encola). NUNCA traga:
// siempre llama al original. Si la nativa sigue arrancando en la 12, aqui
// se ve en el log (primeras 10 llamadas por sesion). Si el simbolo no
// resuelve, se sigue sin el (log una vez en UT_InstallHooks).
typedef void (*StartTrackPlaybackFn)(void*);
static StartTrackPlaybackFn ut_origStartTrackPlayback = nullptr;
static int ut_seenStartTrackCount = 0;
static void UT_StartTrackPlayback_hook(void* self) {
    if (ut_seenStartTrackCount < 10) {
        ut_seenStartTrackCount++;
        Log("StartTrackPlayback llamado (g_current=%d)", g_current);
    }
    if (ut_origStartTrackPlayback) ut_origStartTrackPlayback(self);
}

// ---- ocultar los botones del juego con la rueda abierta (v1.9) ----
// Como el Void Radio Wheel: el mundo se desenfoca y el HUD no se ve. Se
// engancha CTouchInterface::Draw y se salta cuando la rueda, el panel o la
// lista estan abiertos. El hook recibe `self` (this) y lo pasa tal cual al
// original, asi vale tanto si Draw es estatico como si es de instancia.
// Si el simbolo no resuelve, no se hace nada (sin riesgo de cierre).
typedef void (*TouchDrawFn)(void*);
static TouchDrawFn ut_origTouchDraw = nullptr;
static void UT_TouchDraw_hook(void* self) {
    if (g_open || g_settings || g_trackList) return;  // no dibujar botones del juego
    if (ut_origTouchDraw) ut_origTouchDraw(self);
}

// ---- parches de la estacion 12 en el juego (los mismos de SAUserTracks) ----
// Sin ellos, el motor de radio del juego trata la 12 como fuera de rango y
// NO cambia a ella: se queda sonando la estacion anterior por debajo de
// nuestras canciones (doble audio). Los parches quitan ese trato especial
// (comparan contra 0xff en vez de 12) para que la 12 sea una estacion normal
// y su audio nativo sea silencio (en Android no hay User Tracks nativo).
// Se comprueba el valor actual antes de escribir: si no coincide, no se toca.
static uintptr_t UT_LibBase(const char* libName) {
    struct Ctx { const char* lib; uintptr_t base; } c = {libName, 0};
    dl_iterate_phdr([](struct dl_phdr_info* i, size_t, void* d) -> int {
        Ctx* x = (Ctx*)d;
        if (i->dlpi_name && strstr(i->dlpi_name, x->lib)) { x->base = i->dlpi_addr; return 1; }
        return 0; }, &c);
    return c.base;
}
static bool UT_Patch32(uintptr_t addr, uint32_t expected, uint32_t replacement, const char* name) {
    uint32_t cur = *(volatile uint32_t*)addr;
    if (cur == replacement) { Log("UT: parche %s: ya aplicado", name); return true; }
    if (cur != expected) { Log("UT: parche %s: valor inesperado 0x%08X (esperaba 0x%08X): no se aplica", name, cur, expected); return false; }
    long pg = sysconf(_SC_PAGESIZE);
    uintptr_t page = addr & ~((uintptr_t)pg - 1);
    if (mprotect((void*)page, (size_t)pg, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) { Log("UT: parche %s: mprotect fallo", name); return false; }
    *(volatile uint32_t*)addr = replacement;
    __builtin___clear_cache((char*)addr, (char*)addr + 4);
    mprotect((void*)page, (size_t)pg, PROT_READ | PROT_EXEC);
    uint32_t after = *(volatile uint32_t*)addr;
    if (after != replacement) { Log("UT: parche %s: no quedo (0x%08X)", name, after); return false; }
    Log("UT: parche %s aplicado (0x%08X -> 0x%08X)", name, expected, replacement);
    return true;
}

// v1.9.48: escribe un puntero de 64 bits con mprotect, restaurando la
// protección ORIGINAL de la página (leída de /proc/self/maps). Para el
// arreglo de nombres de EMISORA, que puede vivir en .rodata (solo lectura)
// o en .data (ya escribible): restaurar a R+X a ciegas rompería una página
// .data al quitarle la escritura.
static bool UT_WritePtr64(uintptr_t addr, uintptr_t value, const char* name) {
    long pg = sysconf(_SC_PAGESIZE);
    uintptr_t page = addr & ~((uintptr_t)pg - 1);
    int origProt = PROT_READ;  // por defecto, si no se puede leer el mapa
    {
        FILE* f = fopen("/proc/self/maps", "r");
        if (f) {
            char line[512];
            while (fgets(line, sizeof(line), f)) {
                uintptr_t lo = 0, hi = 0; char perms[8] = {0};
                if (sscanf(line, "%lx-%lx %7s", &lo, &hi, perms) == 3) {
                    if (addr >= lo && addr < hi) {
                        origProt = 0;
                        if (perms[0] == 'r') origProt |= PROT_READ;
                        if (perms[1] == 'w') origProt |= PROT_WRITE;
                        if (perms[2] == 'x') origProt |= PROT_EXEC;
                        break;
                    }
                }
            }
            fclose(f);
        }
    }
    if (mprotect((void*)page, (size_t)pg, origProt | PROT_WRITE) != 0) {
        Log("UT: %s: mprotect fallo", name); return false;
    }
    *(volatile uintptr_t*)addr = value;
    __builtin___clear_cache((char*)addr, (char*)addr + 8);
    mprotect((void*)page, (size_t)pg, origProt);
    uintptr_t after = *(volatile uintptr_t*)addr;
    if (after != value) { Log("UT: %s: no quedo (0x%llX)", name, (unsigned long long)after); return false; }
    Log("UT: %s aplicado", name);
    return true;
}
static void UT_ApplyStation12Patches() {
    uintptr_t base = UT_LibBase("libGTASA.so");
    if (!base) { Log("UT: parches 12: sin base de libGTASA"); return; }
    UT_Patch32(base + 0x47c9f8, 0x7100313F, 0x7103FD1F, "menu 12");
    UT_Patch32(base + 0x47f3ac, 0x7100311F, 0x7103FC1F, "salto 12");
    // v1.9.9 los anadio (Alex 1.8.4, "12-slot menu patches") pero CRASHEAN
    // el juego al entrar a opciones de sonido: RadioSelection::Render dibuja
    // un hueco 12 cuya textura es NULL (MenuScreen::DrawSprite, SIGSEGV en
    // libGTASA+0x355044, log aml_crashlog_2_7wfq.txt). Alex ADEMAS asigna la
    // textura radio_TPLAYER en RadioSelection+0x80 en el ctor; sin eso el
    // parche solo no sirve. QUITADOS en v1.9.10 hasta enganchar el ctor como
    // Alex. El menu de pausa vuelve a marcar Radio Off en la 12 (como 1.9.2-1.9.6).
}

// Instala el hook de StartRadio (se llama en Init, con los simbolos ya resueltos).
// Tambien intenta resolver CLoadingScreen::m_bActive para pausar en la carga.
// ---- v1.9.3 (Claude): sonda de simbolos + ocultar CHud::Draw ----
#include <elf.h>

struct SymDumpCtx { const char* lib; uintptr_t base; const ElfW(Phdr)* ph; int phnum; };
static int SymDumpCb(struct dl_phdr_info* i, size_t, void* d) {
    SymDumpCtx* x = (SymDumpCtx*)d;
    if (i->dlpi_name && strstr(i->dlpi_name, x->lib)) { x->base = i->dlpi_addr; x->ph = i->dlpi_phdr; x->phnum = i->dlpi_phnum; return 1; }
    return 0;
}
// Escribe en outPath los simbolos de .dynsym que contengan alguna palabra de
// needles. Devuelve cuantos escribio (<0 = error). Es solo lectura: no hookea
// nada. Con la lista se engancha el dibujo de los botones y se deja visible
// solo el claxon.
static int DumpSymbols(const char* lib, const char* const* needles, int nNeedles, const char* outPath) {
    SymDumpCtx c = {lib, 0, nullptr, 0};
    dl_iterate_phdr(SymDumpCb, &c);
    if (!c.ph) return -1;
    const ElfW(Dyn)* dyn = nullptr;
    for (int k = 0; k < c.phnum; k++) if (c.ph[k].p_type == PT_DYNAMIC) { dyn = (const ElfW(Dyn)*)(c.base + c.ph[k].p_vaddr); break; }
    if (!dyn) return -2;
    auto fix = [&](uintptr_t v) -> uintptr_t { return v < c.base ? c.base + v : v; };  // bionic: desplazamientos; glibc: ya reubicadas
    const ElfW(Sym)* symtab = nullptr; const char* strtab = nullptr;
    const uint32_t* gnuHash = nullptr; const uint32_t* sysvHash = nullptr;
    for (const ElfW(Dyn)* p = dyn; p->d_tag != DT_NULL; p++) {
        switch (p->d_tag) {
            case DT_SYMTAB: symtab = (const ElfW(Sym)*)fix(p->d_un.d_ptr); break;
            case DT_STRTAB: strtab = (const char*)fix(p->d_un.d_ptr); break;
            case DT_GNU_HASH: gnuHash = (const uint32_t*)fix(p->d_un.d_ptr); break;
            case DT_HASH: sysvHash = (const uint32_t*)fix(p->d_un.d_ptr); break;
        }
    }
    if (!symtab || !strtab) return -3;
    uint32_t count = 0;
    if (sysvHash) count = sysvHash[1];
    else if (gnuHash) {
        uint32_t nb = gnuHash[0], symoff = gnuHash[1], bloom = gnuHash[2];
        const uint64_t* bl = (const uint64_t*)(gnuHash + 4);
        const uint32_t* buckets = (const uint32_t*)(bl + bloom);
        const uint32_t* chain = buckets + nb;
        uint32_t mx = 0;
        for (uint32_t b = 0; b < nb; b++) if (buckets[b] > mx) mx = buckets[b];
        if (mx < symoff) count = symoff;
        else { while (!(chain[mx - symoff] & 1)) mx++; count = mx + 1; }
    } else return -4;
    FILE* f = fopen(outPath, "w");
    if (!f) return -5;
    int hits = 0;
    for (uint32_t s = 0; s < count; s++) {
        const ElfW(Sym)& sy = symtab[s];
        if (sy.st_shndx == SHN_UNDEF || sy.st_name == 0) continue;
        const char* nm = strtab + sy.st_name;
        for (int n = 0; n < nNeedles; n++) if (strstr(nm, needles[n])) { fprintf(f, "%s\n", nm); hits++; break; }
    }
    fclose(f);
    return hits;
}

// CHud::Draw (radar, vida, dinero, etc.): se oculta con la rueda/panel/lista
// abiertos. El hook recibe `self` y lo pasa tal cual al original, asi vale
// tanto si Draw es estatico como si es de instancia (igual que el de botones).
typedef void (*HudDrawFn)(void*);
static HudDrawFn ut_origHudDraw = nullptr;
static void UT_HudDraw_hook(void* self) {
    if (g_open || g_settings || g_trackList) {  // rueda/panel/lista abiertos: sin HUD
        static bool logged = false;
        if (!logged) { logged = true; Log("UT: CHud::Draw oculto (rueda abierta)"); }  // v1.9.16: diagnostico (el hook dice ok pero Daniel ve el HUD)
        // no orig: HUD oculto, pero la rueda/panel SI se dibuja abajo
    } else {
        if (ut_origHudDraw) ut_origHudDraw(self);
    }
    // v1.9.92: respaldo de dibujo por CHud::Draw. DrawAll corre sin contexto
    // GL en este telefono (dpy/surf/ctx = 0x0, log 1.9.91); CHud::Draw dibuja
    // el HUD con RenderWare, asi que el contexto SI esta activo aqui. Solo
    // corre si el hook de swap no se instalo.
    if (!g_swapHooked) UT_DrawFallback("CHudDraw");
}

// v1.9.4 (AdvancedSettings de Daniel): los elementos del HUD son widgets
// CWidget (CWidgetPlayerInfo: vida, chaleco, arma, buscado, dinero;
// CWidgetRadar: el radar). AdvancedSettings los referencia por nombre, asi
// que existen en 2.10. Se ocultan con la rueda/panel/lista abiertos. Son
// metodos de instancia: `self` se pasa al original.
typedef void (*WidgetDrawFn)(void*);
static WidgetDrawFn ut_origPlayerInfoDraw = nullptr;
static WidgetDrawFn ut_origRadarUpdate = nullptr;
static void UT_PlayerInfoDraw_hook(void* self) {
    if (g_open || g_settings || g_trackList) {
        static bool logged = false;
        if (!logged) { logged = true; Log("UT: PlayerInfo oculto (rueda abierta)"); }  // v1.9.16: diagnostico
        return;
    }
    if (ut_origPlayerInfoDraw) ut_origPlayerInfoDraw(self);
}
static void UT_RadarUpdate_hook(void* self) {
    if (g_open || g_settings || g_trackList) {
        static bool logged = false;
        if (!logged) { logged = true; Log("UT: Radar oculto (rueda abierta)"); }  // v1.9.16: diagnostico
        return;
    }
    if (ut_origRadarUpdate) ut_origRadarUpdate(self);
}

// v1.9.5 (VHudRadioSyms.txt de Daniel): CTouchInterface::DrawAll(bool) SI
// existe en 2.10 (los 5 nombres que probe en la 1.9.1 eran los equivocados).
// Dibuja TODOS los botones tactiles. Se ocultan con la rueda/panel/lista
// abiertos. El claxon tambien se oculta mientras la rueda esta abierta, pero
// el doble-toque para abrir/cerrar sigue funcionando por POSICION (g_evs),
// no por el dibujo, y el boton flotante queda visible como control principal.
typedef void (*TouchDrawAllFn)(void*, bool);
static TouchDrawAllFn ut_origTouchDrawAll = nullptr;
static void UT_TouchDrawAll_hook(void* self, bool b) {
    if (g_open || g_settings || g_trackList) {  // rueda/panel/lista abiertos: sin botones
        static bool logged = false;
        if (!logged) { logged = true; Log("UT: DrawAll oculto (rueda abierta)"); }  // v1.9.16: diagnostico
        // no orig: botones ocultos, pero la rueda/panel SI se dibuja abajo
    } else {
        if (ut_origTouchDrawAll) ut_origTouchDrawAll(self, b);
    }
    // v1.9.90: respaldo de dibujo cuando eglSwapBuffers no se engancho
    // (pagina no legible): DrawAll corre cada cuadro con contexto GL
    // activo y va despues de los botones del juego, asi la rueda queda
    // encima. Solo corre si el hook de swap no se instalo.
    if (!g_swapHooked) UT_DrawFallback("DrawAll");
}

// v1.9.71: desactivar el cambio de radio por deslizamiento (Daniel: con la
// rueda ya no hace falta, pero el texto del nombre de la emisora debe seguir).
// El script (main.scm, opcodes 0A54/0A55/0A56) pregunta cada cuadro por
// CTouchInterface::IsSwipedLeft/Right(widget 166) y si es true llama a
// RetuneRadio. El hook devuelve false SOLO para el 166 (la region de la
// radio); los demas widgets (cambio de arma 160/161, cuerpo a cuerpo,
// apuntado, etc.) siguen igual. El texto no depende del swipe
// (DisplayRadioStationName arma un temporizador), asi que sigue funcionando
// con la rueda. Firma verificada en el binario: bool (int widgetID /*w0*/,
// int time /*w1*/), estatica, sin this (ldr [m_pWidgets, w0, uxtw #3]).
// NO se engancha RetuneRadio: el dial EMISORA lo usa (ver SwipeRadio-RE.md).
typedef bool (*SwipeCheckFn)(int, int);
static SwipeCheckFn ut_origSwipeLeft = nullptr;
static SwipeCheckFn ut_origSwipeRight = nullptr;
static bool UT_SwipeLeft_hook(int id, int time) {
    if (id == 166) return false;  // region de la radio: sin cambio por deslizamiento
    return ut_origSwipeLeft ? ut_origSwipeLeft(id, time) : false;
}
static bool UT_SwipeRight_hook(int id, int time) {
    if (id == 166) return false;  // region de la radio: sin cambio por deslizamiento
    return ut_origSwipeRight ? ut_origSwipeRight(id, time) : false;
}

static void UT_InstallHooks() {
    // Alex-1.0.0: SIN hook propio de StartRadio (lo engancha Alex: su hook
    // activa Mixtape y llama al StartRadio original con la 12). DoStartRadio
    // llama a g_startTrack y pasa por el hook de Alex. Sin StopRadio-antes
    // EN LOS HOOKS (el bug 1.9.8 era StopRadio DESPUES en un hook: reseteaba
    // la nativa a 13); Alex-1.0.1 lo hace ANTES en DoStartRadio (la llamada
    // directa, no un hook), solo a la 12 y solo con Alex detectado. Los 2
    // parches principales si se aplican (idempotentes: si Alex ya los puso,
    // UT_Patch32 dice "ya aplicado").
    UT_ApplyStation12Patches();  // v1: que la 12 sea estacion normal en el juego
    if (!g_startTrack) { Log("UT: sin StartRadio: la rueda no puede cambiar de emisora"); return; }
    Log("UT: StartRadio sin hook propio (Alex-1.0.0: lo engancha Alex, %p)", (void*)g_startTrack);
    void* h = aml->GetLibHandle("libGTASA.so");
    if (h) {
        ut_loadingActive = (bool*)aml->GetSym(h, "_ZN14CLoadingScreen9m_bActiveE");
        Log("UT: CLoadingScreen::m_bActive %s", ut_loadingActive ? "ok" : "no resolvio (sin pausa en carga)");
        ut_cutsceneRunning = (bool*)aml->GetSym(h, "_ZN12CCutsceneMgr10ms_runningE");
        Log("UT: CCutsceneMgr::ms_running %s", ut_cutsceneRunning ? "ok" : "no resolvio (boton visible en cinematicas)");
        ut_cutsceneProcessing = (bool*)aml->GetSym(h, "_ZN12CCutsceneMgr21ms_cutsceneProcessingE");
        Log("UT: CCutsceneMgr::ms_cutsceneProcessing %s", ut_cutsceneProcessing ? "ok" : "no resolvio");
        ut_cutscenePlayStatus = (int*)aml->GetSym(h, "_ZN12CCutsceneMgr21ms_cutscenePlayStatusE");
        Log("UT: CCutsceneMgr::ms_cutscenePlayStatus %s", ut_cutscenePlayStatus ? "ok" : "no resolvio");
        ut_hudVitalStats = (bool*)aml->GetSym(h, "_ZN4CHud18bDrawingVitalStatsE");
        Log("UT: CHud::bDrawingVitalStats %s", ut_hudVitalStats ? "ok" : "no resolvio");
        ut_theCamera = (void*)aml->GetSym(h, "TheCamera");
        Log("UT: TheCamera %s", ut_theCamera ? "ok" : "no resolvio (sin modo de camara)");
        // Alex-1.0.1: StopRadio se resuelve para DoStartRadio (StopRadio
        // ANTES de StartRadio(12) con Alex detectado; Alex solo lo hace
        // en su RetuneRadio). El log viejo decia "solo diagnostico".
        ut_stopRadio = (StopRadioTrackFn)aml->GetSym(h, "_ZN20CAERadioTrackManager9StopRadioEP21tVehicleAudioSettingsh");
        Log("UT: StopRadio %s (lo usa DoStartRadio antes de la 12 con Alex)", ut_stopRadio ? "ok" : "no resolvio");
        // Alex-1.0.0: SIN hook de RetuneRadio (TrackManager): lo tiene Alex.
        if (g_retuneTrack) Log("UT: RetuneRadio sin hook propio (lo engancha Alex)");
        else Log("UT: RetuneRadio no resolvio");
        // Alex-1.0.0: SIN hook de CAudioEngine::RetuneRadio (lo tiene Alex).
        uintptr_t ar = aml->GetSym(h, "_ZN12CAudioEngine11RetuneRadioEa");
        Log("UT: CAudioEngine::RetuneRadio %s (sin hook propio: lo engancha Alex)", ar ? "existe" : "no resolvio");
        // Alex-1.0.0: SIN hook de CAudioEngine::StartRadio (lo tiene Alex).
        uintptr_t as = aml->GetSym(h, "_ZN12CAudioEngine10StartRadioEaa");
        Log("UT: CAudioEngine::StartRadio %s (sin hook propio: lo engancha Alex)", as ? "existe" : "no resolvio");
        // v1.9.5: CTouchInterface::DrawAll(bool) SI existe (VHudRadioSyms.txt
        // de Daniel): dibuja TODOS los botones tactiles. Los 5 nombres de la
        // sonda (1.9.1) eran los equivocados; la sonda se mantiene por si
        // acaso, pero DrawAll es el que se engancha.
        uintptr_t da = aml->GetSym(h, "_ZN15CTouchInterface7DrawAllEb");
        if (da) {
            aml->Hook((void*)da, (void*)UT_TouchDrawAll_hook, (void**)&ut_origTouchDrawAll);
            Log("UT: hook CTouchInterface::DrawAll %s", ut_origTouchDrawAll ? "ok (botones ocultos con la rueda)" : "no se pudo instalar");
        } else {
            Log("UT: CTouchInterface::DrawAll no resolvio (los botones no se ocultan)");
        }
        // v1.9.71: desactivar el cambio de radio por deslizamiento (Daniel).
        // Solo el widget 166 (region de la radio); el resto sigue igual.
        uintptr_t sl = aml->GetSym(h, "_ZN15CTouchInterface12IsSwipedLeftENS_9WidgetIDsEi");
        if (sl) {
            aml->Hook((void*)sl, (void*)UT_SwipeLeft_hook, (void**)&ut_origSwipeLeft);
            Log("UT: hook CTouchInterface::IsSwipedLeft %s", ut_origSwipeLeft ? "ok (swipe de radio desactivado)" : "no se pudo instalar");
        } else {
            Log("UT: CTouchInterface::IsSwipedLeft no resolvio (el swipe seguira cambiando la radio)");
        }
        uintptr_t sr = aml->GetSym(h, "_ZN15CTouchInterface13IsSwipedRightENS_9WidgetIDsEi");
        if (sr) {
            aml->Hook((void*)sr, (void*)UT_SwipeRight_hook, (void**)&ut_origSwipeRight);
            Log("UT: hook CTouchInterface::IsSwipedRight %s", ut_origSwipeRight ? "ok (swipe de radio desactivado)" : "no se pudo instalar");
        } else {
            Log("UT: CTouchInterface::IsSwipedRight no resolvio (el swipe seguira cambiando la radio)");
        }
        // v1.9: ocultar los botones del juego con la rueda abierta.
        // CTouchInterface::Draw no existe en 2.10; se sondean otros nombres
        // para encontrar el que dibuja los botones (se registra en el log).
        static const char* kTouchDrawNames[] = {
            "_ZN15CTouchInterface4DrawEv",
            "_ZN15CTouchInterface6RenderEv",
            "_ZN15CTouchInterface12DrawWidgetsEv",
            "_ZN15CTouchInterface11DrawButtonsEv",
            "_ZN15CTouchInterface10DrawWidgetEv",
        };
        for (int i = 0; i < 5; i++) {
            uintptr_t tn = aml->GetSym(h, kTouchDrawNames[i]);
            Log("UT: sonda botones: %s %s", kTouchDrawNames[i], tn ? "EXISTE" : "no");
            if (tn && !ut_origTouchDraw) {
                aml->Hook((void*)tn, (void*)UT_TouchDraw_hook, (void**)&ut_origTouchDraw);
                Log("UT: hook botones %s", ut_origTouchDraw ? "ok (botones ocultos con la rueda)" : "no se pudo instalar");
            }
        }
        // Alex-1.0.1: SI hook de ReportFrontendAudioEvent (bloqueo 0x22):
        // Alex solo lo bloquea cuando su mixtape ya esta activo; la 0x22
        // que dispara al entrar a la 12 se escapaba y sonaba estatica. El
        // hook traga 0x22 solo con Alex detectado y en la 12 (ver el cuerpo
        // de UT_ReportAudioEvent_hook); los demas eventos pasan igual.
        uintptr_t ra = aml->GetSym(h, "_ZN12CAudioEngine24ReportFrontendAudioEventEiff");
        if (ra) {
            aml->Hook((void*)ra, (void*)UT_ReportAudioEvent_hook, (void**)&ut_origReportAudioEvent);
            Log("UT: hook ReportFrontendAudioEvent %s", ut_origReportAudioEvent ? "ok (bloqueo 0x22 en la 12 con Alex)" : "no se pudo instalar (puede quedar estatica)");
        } else {
            Log("UT: ReportFrontendAudioEvent no resolvio (sin bloqueo 0x22 propio)");
        }
        // Alex-1.0.1: SI hook de CAEFrontendAudioEntity::AddAudioEvent
        // (segundo bloqueo 0x22): misma compuerta que el anterior.
        uintptr_t fae = aml->GetSym(h, "_ZN22CAEFrontendAudioEntity13AddAudioEventEiff");
        if (fae) {
            aml->Hook((void*)fae, (void*)UT_FrontendAddAudioEvent_hook, (void**)&ut_origFrontendAddAudio);
            Log("UT: hook CAEFrontendAudioEntity::AddAudioEvent %s", ut_origFrontendAddAudio ? "ok (sin estatica 0x22 por la entidad)" : "no se pudo instalar (puede quedar estatica)");
        } else {
            Log("UT: CAEFrontendAudioEntity::AddAudioEvent no resolvio (sin segundo bloqueo 0x22)");
        }
        // Alex-1.0.2: hook SOLO diagnostico de StartTrackPlayback (nunca
        // traga: siempre pasa al original). Si no resuelve, se sigue sin el.
        uintptr_t stp = aml->GetSym(h, "_ZN16CAEAudioHardware18StartTrackPlaybackEv");
        if (stp) {
            aml->Hook((void*)stp, (void*)UT_StartTrackPlayback_hook, (void**)&ut_origStartTrackPlayback);
            Log("UT: hook StartTrackPlayback %s", ut_origStartTrackPlayback ? "ok (solo diagnostico, siempre pasa al original)" : "no se pudo instalar");
        } else {
            Log("UT: StartTrackPlayback no resolvio (sin diagnostico de pista nativa)");
        }
        // Alex-1.0.0: sin silenciar la nativa 12 (Alex la activa y la silencia).
        // v1.9.11 (Alex 1.8.4, RE2): menu Mixtape sin crash — el ctor de
        // RadioSelection de ALEX asigna radio_TPLAYER y luego los parches del menu.
        {   // v1.9.20: FrontEndMenuManager (el sistema de menus; ahi puede
            // vivir la emisora que muestra EMISORA). Para el volcado.
            // v1.9.21: CORRECCION — la direccion del simbolo ES el objeto
            // (en VHudRadio.cpp sim==obj); en la 1.9.20 se desreferencio
            // (*(void**)mm) y dio NULL porque los primeros bytes del objeto
            // son 0. Ahora se usa la direccion directamente.
            uintptr_t mm = aml->GetSym(h, "FrontEndMenuManager");
            if (!mm) mm = aml->GetSym(h, "_ZN13CMenuManager18FrontEndMenuManagerE");
            if (mm) { ut_menuManager = (void*)mm; Log("UT: FrontEndMenuManager ok (%p)", ut_menuManager); }
            else Log("UT: FrontEndMenuManager no resolvio (sin volcado del menu)");
            // v1.9.27: MobileSettings::settings (RE de libGTASA.so: su +0x240 int es
            // lo que AudioScreen::C2Ev reaplica al abrir opciones de sonido)
            uintptr_t mst = aml->GetSym(h, "_ZN14MobileSettings8settingsE");
            if (mst) { ut_mobileSettings = (void*)mst; Log("UT: MobileSettings::settings ok (%p)", ut_mobileSettings); }
            else Log("UT: MobileSettings::settings no resolvio (sin sincronia de EMISORA)");
            // v1.9.46: el juego lee settings via GOT 0x851498 (RadioSelection::Render,
            // SettingSelection::Render, C2Ev). Leer ese slot para obtener el objeto
            // REAL que el juego usa; si difiere de GetSym, ahi esta el desajuste.
            {
                uintptr_t base = UT_LibBase("libGTASA.so");
                if (base) {
                    void** gotSlot = (void**)(base + 0x851498);
                    void* real = *gotSlot;
                    ut_mobileSettingsReal = real;
                    int msGet = ut_mobileSettings ? *(int*)((char*)ut_mobileSettings + 0x240) : -1;
                    int msReal = real ? *(int*)((char*)real + 0x240) : -1;
                    Log("UT: settings GOT=%p (MS+0x240=%d) GetSym=%p (MS+0x240=%d) %s", real, msReal, ut_mobileSettings, msGet, (real == ut_mobileSettings) ? "iguales" : "DIFERENTES");
                }
            }
        }
        // Alex-1.0.0: GetTexture solo se resuelve para diagnostico (Alex es
        // quien asigna radio_TPLAYER). El ctor LIGERO se instala aunque
        // GetTexture no resuelva: no la usa.
        ut_getTexture = (GetTextureFn)aml->GetSym(h, "_ZN22TextureDatabaseRuntime10GetTextureEPKc");
        Log("UT: TextureDatabaseRuntime::GetTexture %s (solo diagnostico: la textura la asigna Alex)", ut_getTexture ? "ok" : "no resolvio");
        {
            uintptr_t rsc = aml->GetSym(h, "_ZN11AudioScreen14RadioSelectionC2Ev");
            if (rsc) {
                aml->Hook((void*)rsc, (void*)UT_RadioSelectionCtor_hook, (void**)&ut_origRadioSelectionCtor);
                Log("UT: hook AudioScreen::RadioSelection %s", ut_origRadioSelectionCtor ? "ok (ctor LIGERO: solo sincronia, sin textura ni parches)" : "no se pudo instalar");
            } else {
                Log("UT: AudioScreen::RadioSelection no resolvio");
            }
            // v1.9.12 (Alex 1.8.4, RE3): destructor — al cerrar el menu se acaba el preview.
            uintptr_t rsd = aml->GetSym(h, "_ZN11AudioScreen14RadioSelectionD2Ev");
            if (rsd) {
                aml->Hook((void*)rsd, (void*)UT_RadioSelectionDtor_hook, (void**)&ut_origRadioSelectionDtor);
                Log("UT: hook AudioScreen::RadioSelectionDtor %s", ut_origRadioSelectionDtor ? "ok" : "no se pudo instalar");
            } else {
                Log("UT: AudioScreen::RadioSelectionDtor no resolvio");
            }
            // v1.9.32: constructor de AudioScreen — sincronizar EMISORA ANTES
            // de que C2Ev construya los SettingSelection (la fila EMISORA
            // copia el valor al construirse; escribir despues llega tarde).
            uintptr_t asc = aml->GetSym(h, "_ZN11AudioScreenC2Ev");
            if (asc) {
                aml->Hook((void*)asc, (void*)UT_AudioScreenCtor_hook, (void**)&ut_origAudioScreenCtor);
                Log("UT: hook AudioScreen::AudioScreen %s", ut_origAudioScreenCtor ? "ok (EMISORA nace sincronizada)" : "no se pudo instalar");
            } else {
                Log("UT: AudioScreen::AudioScreen no resolvio (EMISORA puede nacer vieja)");
            }
            // v1.9.12 (Alex 1.8.4, RE3): nombre EMISORA — FEA_NON -> FEA_MP3 con Mixtape sonando.
            uintptr_t kg = aml->GetSym(h, "_ZN7CKeyGen15GetUppercaseKeyEPKc");
            if (kg) {
                aml->Hook((void*)kg, (void*)UT_GetUppercaseKey_hook, (void**)&ut_origGetUppercaseKey);
                Log("UT: hook CKeyGen::GetUppercaseKey %s", ut_origGetUppercaseKey ? "ok (EMISORA con nombre de User Tracks)" : "no se pudo instalar (EMISORA dira Radio Off)");
            } else {
                Log("UT: CKeyGen::GetUppercaseKey no resolvio (EMISORA dira Radio Off)");
            }
            // v1.9.40: CText::Get — la fila EMISORA resuelve su nombre aqui
            // (Render llama CText::Get(clave) y NO pasa por GetUppercaseKey).
            uintptr_t ct = aml->GetSym(h, "_ZN5CText3GetEPKc");
            if (ct) {
                aml->Hook((void*)ct, (void*)UT_CTextGet_hook, (void**)&ut_origCTextGet);
                Log("UT: hook CText::Get %s", ut_origCTextGet ? "ok (EMISORA por texto directo)" : "no se pudo instalar");
            } else {
                Log("UT: CText::Get no resolvio (EMISORA por texto no disponible)");
            }
        }
        // 2.0: sin hook DisplayRadioStationName (la nativa 12 ya es 12).
        // v1.9.35: SettingSelection::Render — la fila EMISORA lee MS+0x240 en
        // vivo en cada dibujado. El simbolo NO esta en .dynsym, asi que se
        // engancha por direccion (libGTASA+0x361c3c, confirmado por RE).
        {
            uintptr_t sr = UT_LibBase("libGTASA.so") + 0x361c3c;
            if (sr != 0x361c3c) {
                aml->Hook((void*)sr, (void*)UT_SettingRender_hook, (void**)&ut_origSettingRender);
                Log("UT: hook SettingSelection::Render %s", ut_origSettingRender ? "ok (EMISORA leida en vivo)" : "no se pudo instalar");
            } else {
                Log("UT: SettingSelection::Render sin base libGTASA (sin fix de EMISORA)");
            }
        }
        // v1.9.42: RadioSelection::Render — el icono del dial se resalta
        // leyendo MS+0x240 en vivo (0x363ea4). El simbolo SI esta en .dynsym.
        {
            uintptr_t rr = aml->GetSym(h, "_ZN11AudioScreen14RadioSelection6RenderEP12SelectScreen9CVector2DS3_f");
            if (rr) {
                aml->Hook((void*)rr, (void*)UT_RadioSelRender_hook, (void**)&ut_origRadioSelRender);
                Log("UT: hook RadioSelection::Render %s", ut_origRadioSelRender ? "ok (icono del dial sincronizado)" : "no se pudo instalar");
            } else {
                Log("UT: RadioSelection::Render no resolvio (icono del dial puede salir viejo)");
            }
        }
        // v1.9.44: SelectScreen::Render — el padre que dibuja todo el menu
        // (filas + tira de iconos). Escribir MS+0x240 aqui cubre la tira,
        // que se dibuja antes que la fila EMISORA.
        {
            uintptr_t sr2 = aml->GetSym(h, "_ZN12SelectScreen6RenderEi");
            if (sr2) {
                aml->Hook((void*)sr2, (void*)UT_SelectRender_hook, (void**)&ut_origSelectRender);
                Log("UT: hook SelectScreen::Render %s", ut_origSelectRender ? "ok (menu dibujado con EMISORA de la rueda)" : "no se pudo instalar");
            } else {
                Log("UT: SelectScreen::Render no resolvio");
            }
        }
        // v1.9.3 (Claude): ocultar el HUD (CHud::Draw) con la rueda abierta.
        uintptr_t hd = aml->GetSym(h, "_ZN4CHud4DrawEv");
        if (hd) {
            aml->Hook((void*)hd, (void*)UT_HudDraw_hook, (void**)&ut_origHudDraw);
            Log("UT: hook CHud::Draw %s", ut_origHudDraw ? "ok (HUD oculto con la rueda)" : "no se pudo instalar");
        } else {
            Log("UT: CHud::Draw no resolvio (el HUD no se oculta)");
        }
        // v1.9.4 (AdvancedSettings): ocultar los widgets del HUD
        // (CWidgetPlayerInfo: vida/chaleco/arma/buscado/dinero; CWidgetRadar).
        uintptr_t pi = aml->GetSym(h, "_ZN17CWidgetPlayerInfo4DrawEv");
        if (pi) {
            aml->Hook((void*)pi, (void*)UT_PlayerInfoDraw_hook, (void**)&ut_origPlayerInfoDraw);
            Log("UT: hook CWidgetPlayerInfo::Draw %s", ut_origPlayerInfoDraw ? "ok (info del jugador oculta con la rueda)" : "no se pudo instalar");
        } else {
            Log("UT: CWidgetPlayerInfo::Draw no resolvio");
        }
        uintptr_t ru = aml->GetSym(h, "_ZN12CWidgetRadar6UpdateEv");
        if (ru) {
            aml->Hook((void*)ru, (void*)UT_RadarUpdate_hook, (void**)&ut_origRadarUpdate);
            Log("UT: hook CWidgetRadar::Update %s", ut_origRadarUpdate ? "ok (radar oculto con la rueda)" : "no se pudo instalar");
        } else {
            Log("UT: CWidgetRadar::Update no resolvio");
        }
        // v1.9.3 (Claude): volcado de simbolos para enganchar el dibujo de los
        // botones y dejar visible solo el claxon.
        {
            static const char* nd[] = {"Widget", "Touch", "Hud", "Radar"};
            std::string out = g_gameDataDir + "/VHudRadioSyms.txt";
            int n = DumpSymbols("libGTASA.so", nd, 4, out.c_str());
            Log("UT: volcado de simbolos: %d -> %s", n, out.c_str());
        }
    }
}
