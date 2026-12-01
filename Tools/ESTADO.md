# Viper — banco de pruebas del acompañante

Estado al **27-11-2026**. Escrito para poder retomarlo sin la conversación en que se construyó.

---

## 1. Qué hay

### El laboratorio en el navegador
Una página que simula al detective y a Marci con **las mismas fórmulas que el C++**, para ajustar
y medir sin abrir el motor.

- Publicada: <https://claude.ai/artifact/Qs18bZmmhHkf1fYhr8Cs6p> (versión 18)
- Copia local, **la que hay que usar para el botón Push**: `Tools/FollowLab.html`
- Arriba: **Play / Build the map**. Derecha: los controles del modo activo. Abajo: todas las
  variables, con su explicación al pasar el ratón.

Qué sabe hacer: editor de mapas (cubos, mover, borrar, puntos de ruta), **generador de laberintos**
con parámetros, colisiones, **A\* con las esquinas tiradas** para los dos personajes,
click-to-move, y *Play as the AI*.

**Decide como `ST_Companion` (27-11).** `stepCompanion` replica `Root/Follow` estado por estado:
misma prioridad (ComeOver, EyeContact, RoamArea, WanderOff, IdleBreak, WalkWithYou), condiciones
de entrada solo al re-seleccionar, y un estado en marcha solo cede por sus transiciones o al
terminar su task. Añadidos *IdleBreak* (`idle`) y *WanderOff* (`wander`, alrededor de sus pies);
`roaming` pasa a ser `bLeaderSettled` (no se cancela al mirarla). Los umbrales del árbol están en
el grupo *Idle moments (game states)* y en *Attention* con `tree:true`: **no** salen en
ViperTune/Push porque viven en el asset, no en la task. Si cambias el árbol, cambia aquí también.
Lo único que no se replica: *TalkingToYou* (la web no habla) y la navegación (A\* vs navmesh).

**Hallazgo al igualarla:** si está lejos mientras camina contigo (*WalkWithYou*) y la miras, no
llega a *ComeOver*: al notarte (0,8 s) nada más vale aún (ComeOver pide 3 s, EyeContact < 5 m), y
*WalkWithYou* la trae **corriendo** por la distancia. ComeOver solo aparece si está paseando o
parada cuando empiezas a mirarla. Pasa igual en el juego.

**Arreglado (28-11), en el juego y en la web: "que venga andando".** Es la regla original: si la
miras fijamente se para y se gira; si está lejos y sigues mirándola, se acerca.
- *EyeContact* ya **no tiene límite de distancia**: entra con `NoticesMe & !LeaderIsMoving`.
  Lejos, se para donde está y te mira (con `bComeToRest` no echa a andar).
- Transición nueva *EyeContact* → Follow con `NoticesMe & TimeLookedAt>3 & Dist>500`, que
  re-selecciona *ComeOver* (andando a 300) en cuanto se cumple.
- *WalkWithYou* reconstruida: la transición hacia EyeContact ya no mira la distancia.
- Todas las `OnTick` de `Root/Follow` llevan el retardo de 0,15 s que tenían las hechas a mano
  (las creadas por la herramienta no lo traían).
- Copia previa: `Backups/ST_Companion_2026-11-27_2356_eyecontact500.uasset`.
Simulado (`sim-check scenario`, 3 veces): "lejos y mirándola" = rest 2,2 s → approach 10,8 s,
8,5 m andando; sin la carrera de *follow*. La web no replica el retardo de 0,15 s.
En juego (`run_st_look14..15`): sin errores, EyeContact a ~4,5 m y vuelta a RoamArea al apartar
la vista. **El caso lejano (>5 m) no salió en juego** (la distancia al empezar a mirarla es azar).

**`InitMap` (28-11):** borrada `BP_Companion_C_1` (la puesta a mano, sin etiqueta) y guardado.
Queda solo la del toolset (`C_4` en el editor). Ojo: la del mapa **no estaba guardada** en disco
hasta entonces, y los nombres de instancia del editor no son los del juego; por eso
`scenario_lookat.txt` busca `BP_Companion` y no un nombre exacto. Copia previa del nivel:
`Backups/InitMap_2026-11-28_0014.umap`.

### En el motor
| Pieza | Dónde |
|---|---|
| Nodos del StateTree del acompañante | `Source/Multiplayer_GAS/*/AI/ViperCompanionStateTreeNodes.*` |
| Memoria que sobrevive a la re-selección de estados | `AI/ViperCompanionAIController.h` |
| Piloto IA que juega al jugador | `Player/ViperTestPilotController.*` |
| Comandos de consola | `Player/ViperPlayerController.*` |
| Toolset MCP que construye el mapa | `Content/Python/viper_map_toolset/` |
| Puente para el botón Push | `Source/Multiplayer_GASEditor/*/ViperMapPushLibrary.*` |
| Editar estructura/bindings de StateTrees | `Source/Multiplayer_GASEditor/*/ViperStateTreeEditLibrary.*` + `Content/Python/viper_map_toolset/toolsets/viper_statetree.py` |
| Permiso de esa única llamada remota | `Config/DefaultRemoteControl.ini` |

---

## 2. Cómo se usa

### Montar un mapa en el editor
1. Genera el laberinto en `Tools/FollowLab.html` (abierta **desde disco**, doble clic).
2. **Push to Unreal**. Si responde que https no puede llamar a http, estás en la publicada.
3. En el editor: **Build → Build Paths** (sin esto el navmesh no ve los cubos) y **Ctrl+S**.
4. Borra el `PlayerStart` viejo del nivel: con dos, el spawn es aleatorio y los tests mienten.

El editor tiene que arrancar con los dos servidores:

    UnrealEditor.exe <ruta>.uproject -ExecCmds="ModelContextProtocol.StartServer, WebControl.StartServer"

Ninguno arranca solo: el del MCP se desactivó en agosto porque rompía el empaquetado
(salía `Cook failed` siendo mentira), y el web de Remote Control nunca arranca por defecto.

### Jugar
En la consola del editor, dentro de Play:

    ViperPlayAs ai            // el piloto recluta a Marci y recorre las pistas
    ViperPlayAs player        // retira el piloto, el pawn es tuyo
    Viper.Companion.Debug 1   // qué está decidiendo Marci

### Pruebas sin nadie al teclado
    Tools/TestBench/run.sh <nombre> <segundos> <scenarios/escenario.txt>
    py -I Tools/TestBench/analyze3.py --brief D:/Multiplayer_GAS/Diffs/run_<nombre>.log

Cada escenario es una lista de comandos de consola. **Las comas separan comandos** en
`-ExecCmds`, así que las listas internas (los recorridos del piloto) usan `+`.

### Comprobaciones automáticas
Desde `Tools/TestBench/`. Leen el script directamente de `Tools/FollowLab.html`, así que siempre
prueban la web tal como está (no hay copia aparte del .js que pueda desfasarse).

    node editor-check.js     // 71: editor de mapas, colisiones, A*, mirada, laberintos
    node sim-check.js scenario
    py -I toolset-check.py   // 37: el contrato entre la web y el editor
    node export-map.js       // un laberinto aleatorio en el JSON de "Copy for Unreal"

---

## 3. Lo que costó encontrar (para no volver a tropezar)

- **Una sola ejecución no es evidencia.** Hay aleatoriedad en todo; se comparan 3 repeticiones.
  Ya hubo que retirar una conclusión por esto.
- Un `PlayerController` **sin `ULocalPlayer` no es local**, y `CharacterMovementComponent` no
  mueve su pawn. Por eso el piloto se crea como segundo jugador local.
- La interacción exige `APlayerController` en `IViperInteractableInterface::Interact`, y los
  candidatos salen de solapes, no del trazo. Interactuar en el mismo frame en que giras falla:
  el personaje elige a qué mira en su propio Tick.
- `AController` ya tiene miembros `Pawn` y `Character`; el módulo compila el sombreado como error.
- `EPathFollowingRequestResult` vive en `Navigation/PathFollowingComponent.h`, no en `AIController.h`.
- Con el **editor abierto no se compila** (Live Coding), y un proceso de juego olvidado hace que
  el log que leas después sea del binario viejo.
- El Python del editor **solo se lee al arrancar**: tocarlo obliga a reiniciar.
- En `ctypes` hay que declarar `argtypes` en **todas** las llamadas, o un handle de 64 bits da
  `OverflowError`.
- `cornerAround` adivinaba una esquina y una vez mandó al acompañante 50 m a la equivocada: de ahí
  que ahora haya A\* de verdad.

---

## 3b. Atención compartida (28-11): mira lo que tú miras

Primera de las mejoras "más humano" (investigación en la conversación del 28-11: Ellie, Elizabeth,
Uncharted 4; seguir la mirada sube la presencia social en estudios con robots).
- **Evaluador** (datos, sin decisiones): `LeaderFocusPoint`, `LeaderFocusActor`,
  `TimeLeaderFocused`, `bLeaderStudying`. Un interactuable dentro de `FocusSnapAngle` (8°) de tu
  vista gana al rayo; si no, el rayo hasta el primer obstáculo (`FocusMaxDistance` 1500). Mismo
  foco = mismo actor, o punto a menos de `FocusRadius` (150). Gracia `FocusBreakGrace` 0,4 s.
  Studying = foco válido, no la miras a ella, y `FocusHoldTime` (1,5 s) cumplido. La vista se
  calcula ya fuera del límite de 9 m del contacto visual. Log: `focus= studying= on=`.
- **Árbol**: *ShareAttention* (copia de EyeContact) entre EyeContact y RoamArea; su `Look At`
  ligado a `LeaderFocusActor`/`LeaderFocusPoint`, `bTurnBody` on, `bBreakEyeContact` off.
  WalkWithYou y RoamArea le ceden el paso. Copia previa: `Backups/ST_Companion_2026-11-28_0055_antes-shareattention.uasset`.
- **Web**: lo mismo (`share`), casilla *Look at the nearest clue*, líneas punteadas hacia el foco,
  parámetros en *Attention* con `tree:true`. `sim-check`: fase *you study a clue* → share ~7,9 s de
  10 y vuelta a roam en 0,2-0,4 s al apartar la vista (3 de 3).
- **Juego**: `scenario_share.txt` (piloto mira una pista a los 60 s, 25 s; a los 90 s la mira a ella).
  Primera versión: se activaba mirando **cualquier pared** (la congelaba 40 s) y no reconocía una
  pista a 40 cm. Corregido: solo cuentan interactuables (`LeaderFocusActor`), el margen crece de
  cerca (`FocusTargetRadius` 60) y un objeto sustituye a un punto en el acto. `run_st_share5..6`:
  `on=ViperClueActor_27 studying=1`, y al mirarla `notices=1 studying=0`. Sin errores.

Fase 2, sin hacer: colocarse a tu lado mirando la pista. (Señalar con la mirada: hecho, ver 3c.)

## 3c. Más humano: mirada, reacción, espacio y formación (28-11)

Todo en las tasks (el "cómo"), sin decisiones nuevas en C++; mismos nombres y valores en la web.
Diff: `D:/Multiplayer_GAS/Diffs/2026-11-28_1111_companion-human/`. Copia previa del asset:
`Backups/ST_Companion_2026-11-28_1112_antes-humano.uasset` (el asset ya recoge los valores nuevos).

| Cambio | Dónde | Parámetros (por defecto) | Comprobado |
|---|---|---|---|
| Rompe el contacto visual a ritmo humano (normal, mirada corta y algo hacia abajo) | `Look At` | `MeanHoldTime` 2,2 / `HoldTimeSpread` 0,6, `Min/MaxHoldTime` 1,2/3,5, apartar 0,4–1,0 s, 10–25°, `GlanceDownAngle` 8 | web (tramos 1,2–3,5 s) |
| Tiempo de reacción al arrancar (no al parar) | `Follow Leader` | `ReactionTimeMean` 0,35, `ReactionTimeSpread` 0,1 (0,15–0,7 s) | web (0,24–0,47 s) |
| No se planta en tu camino ni en pasos estrechos; si vas hacia ella, se aparta de lado | `Follow Leader` | `LeaderPathConeAngle` 35, `LeaderPathConeLength` 400, `MinStandWidth` 140, `StepAsideDistance` 250 | web: lateral 94–124 cm frente a recular 175–298 |
| A tu lado en abierto y despacio; en fila en pasillos | `Follow Leader` | `SideBySideMaxLeaderSpeed` 220, `SideBySideMinWidth` 400, `SideBySideAngle` 75, `SideBySideDistance` 170, `CorridorWidth` 250, `FormationBlendTime` 1 | web: al lado 73% a 150 cm/s; fila 100% en pasillo de 220 |
| Señala con la mirada lo que encuentra (cosa → tú → cosa) | `Wander` | `bGazeLeadOnFinds`, `GazeLeadMaxDistance` 1200, `GazeLeadFindLookTime` 1,0, `GazeLeadLeaderLookTime` 0,75 | **web y juego** (`GAZE LEAD: glancing at you for 0.86s`) |

Juego (`run_st_human_look`, `run_st_human_share`): sin errores; ahí solo se ve la mirada que señala.
Escenario nuevo `scenario_walk.txt` (recluta, pasea a 150, luego a 300, y va hacia ella), con el
comando nuevo `ViperPilotSpeed <cm/s>` (cambia `WalkSpeed` del pawn del piloto por reflexión):
- Al lado paseando a 150: `slot=75deg/170` casi todo el paseo; a 300 vuelve a `35deg/280`.
- Reacción al arrancar: 0,26–0,45 s. Apartarse: `STEP ASIDE 228 to the right` (el piloto la
  persigue porque su orden es ir hasta ella, así que acaba a 68 cm: es la prueba, no el gesto).
- **Corregido aquí:** paseando tú a 150, al cambiar de dirección ella se quedaba 5-8 m atrás y
  **corría a 400-680 cm/s**. Nuevo tope `StrollCatchUpFactor` 1,6 × su paso (≈320) mientras paseas,
  salvo a más de `StrollCatchUpMaxGap` 1100. Medido: máx. 320 (una muestra de 515, a más de 11 m),
  y sigue al lado 70-73% en la web.
- En fila en pasillo: no se ve, los pasillos del laberinto miden más de 360 cm (umbral 250).
Límite conocido: si vas hacia ella rápido (300 cm/s desde 2,2 m) aún os rozáis: reacción + rampa
no le dan tiempo.

### RoamArea frente a lo nuevo (28-11, tarde)

RoamArea (deambular por el área donde te paraste) chocaba con tres cosas:

| Problema | Arreglo | Dónde | Medido |
|---|---|---|---|
| Al irte, seguía a lo suyo hasta que estabas a 7,5 m del ancla: la reacción de 0,35 s llegaba tarde | Deja el área en cuanto sales del círculo de 4 m (`LeaderLoiterRadius`) caminando hacia fuera durante `LeaveAreaConfirmTime` 0,3 s | evaluador (hecho `bLeaderSettled`) | web: 1,72 s / 489 cm frente a 2,60 s / 752 cm; juego: `LEFT THE AREA 447 from the anchor (walking out)` |
| Mientras deambula no te dejaba paso | `Wander` se aparta de lado si vas hacia ella (mirándote), a paso `StepAsideSpeed` 320, y luego sigue; no elige sitios en tu camino mientras andas | `Wander`: `StepAsideDistance` 250, `LeaderPathConeAngle` 35, `StepAsideMinLeaderSpeed` 20, `StepAsideClearance` 180, `StepAsideSpeed` 320, `AvoidLeaderPathLength` 500 | web: distancia mínima 194 frente a 90; juego: `wander \| STEP ASIDE 180 to the right` |
| Si estabas mirando una pista y echabas a andar, entraba y salía de RoamArea cada 0,16 s (salía por *Studying* pero entraba sin mirarlo) | Condición de entrada `!Studying` en RoamArea | `ST_Companion` (copia previa `Backups/ST_Companion_2026-11-28_1245_antes-roam-studying.uasset`) | juego (`run_roamfix2`): ya no entra y sale; al echar a andar desde una pista hace `follow | STEP ASIDE` y luego vuelve a RoamArea |

Escenario `scenario_roam.txt`: recluta, va hacia ella, se aleja (`ViperPilotWander 2000`), y repite.
`sim-check.js scenario` añade cuatro fases al final (deambular, irte, deambular, ir hacia ella).
Lo que queda igual: dentro del área no camina a tu lado (es la idea de RoamArea).

### Patrulla menos forzada (28-11, tarde)

Lo que la hacía parecer una guardia de ronda, y cómo queda:

| Antes | Ahora | Dónde |
|---|---|---|
| *WanderOff*: a los 6 s parado, 60% de veces, se iba a puntos al azar a su alrededor (hasta 14 m de ti) | **Desactivado** en el árbol (sigue en el asset; `set_state_enabled` lo reactiva) | `ST_Companion` |
| *RoamArea* iba a cualquier sitio, y sin nada que mirar, a suelo vacío; alternaba entre las dos cosas más cercanas cada 2,5 s | Solo va a cosas que **no ha mirado** en los últimos `ExaminedMemoryTime` 120 s; sin nada nuevo, se queda contigo. El árbol entra solo con `bHasThingToExamine` (evaluador: `NumThingsToExamine` en `FindSearchRadius` 600 del ancla) | controlador (`MarkExamined`/`WasExaminedRecently`), evaluador, `Wander.bFindsOnly`, `ST_Companion` |
| Miraba cada cosa 2,5 s exactos | Entre 3 y 6 s (`DwellTime`/`DwellTimeMax`) | RoamArea `Wander` |
| Área de 7,5 m | 6 m (`MaxLeashFromLeader`, `WanderRadius`, `FindSearchRadius`); salir del área sigue a 7,5 m o al irte (`LeaveAreaConfirmTime`) | RoamArea, evaluador |
| Al terminar algo (mirar una cosa, una mirada tuya) volvía andando a su sitio de antes | Si está a menos de `StayWhereSheIsDistance` 450, a la vista y fuera de tu camino, **se queda donde está** | `Follow Leader` (EnterState) |
| Si lo que queda está pegado a ti o fuera del navmesh, entraba y fallaba en bucle | Lo da por visto (se ve desde ahí) | `Wander` |

La web además perdía su sitio cada vez que la mirabas (en el juego vive en el controlador y no):
corregido para que haga lo mismo. Medido en la web, 60 s quieto junto a tres cosas: antes 48 m
andados y 10 sitios distintos; ahora 10-11 m, las tres cosas una vez y el resto quieta (idle,
mirada). Herramientas nuevas: `set_state_enabled`, `set_node_property` (`ViperStateTreeTools`).
Copia previa del asset: `Backups/ST_Companion_2026-11-28_1400_antes-patrulla.uasset`.
Escenario: `scenario_patrol.txt` (recluta, quieto ~90 s, se va). En juego (`run_patrol2/3`): mira
`ViperClueActor_28`, `_25` y `_29` una vez cada una (3,5-6 s), luego idle breaks a tu lado; al irte
`LEFT THE AREA 491 (walking out)`; al volver de una pausa `STAYS where she is, 226 from them`.
Corregido al probar: marcaba como vista solo si llegaba al punto exacto (el navmesh a veces no
deja) y volvía a la misma cosa cada 4 s; el evaluador recontaba cada 0,5 s y RoamArea fallaba en
bucle mientras (ahora recuenta al marcar, `GetExaminedRevision`); y la transición de WalkWithYou
hacia RoamArea no pedía `bHasThingToExamine` ni `!Studying`, así que salía y volvía cada 0,15 s.

### Mirada al caminar (28-11, tarde)

Investigación: al cambiar de dirección, los ojos y luego la cabeza se adelantan al cuerpo
(Hollands et al. 2002; estudios de RV de McGill y DLR); caminando y hablando se mira mucho menos
al otro que de pie, pero se sigue mirando para mostrar que se va juntos (Mayor & Bangerter 2016).
En el juego, *WalkWithYou* tenía un `Look At` al jugador todo el rato (con apartes cortos): leía
como mirarte fijamente mientras andáis.

Ahora `Follow Leader` lleva la cabeza en *WalkWithYou* (`bWalkingGaze`, el `Look At` quitado con
`remove_task`). Por prioridad:

| Mirada | Cuándo | Parámetros |
|---|---|---|
| Te busca | te pierde de vista más de `SearchAfterLostSight` 0,8 s: mira donde te vio por última vez | |
| Te mira al acercarte | vas hacia ella desde menos de `ApproachGlanceDistance` 700 | |
| "Ahí estás" | al volver a verte, `FoundAgainGlanceTime` 0,8 s | |
| Al pasar | algo sin ver a menos de `PassingGlanceDistance` 450, delante o al lado (`PassingGlanceAngle` 100), 0,8–1,4 s; no vuelve a mirarlo en 90 s (`MarkNoticed`, aparte de "examinado") | |
| Te mira de vez en cuando | andando cada 6–14 s, 0,5–0,9 s; parados cada 3–7 s, 1,2–2,5 s; no si estás a más de 140° de su frente; y al echar a andar contigo | `CheckInInterval*`, `CheckInDuration*`, `CheckInMaxAngle` |
| Esquinas | a menos de `CornerLookDistance` 300 de un giro de más de 30° en su camino, mira por dónde va a girar | `CornerLookMinTurn` |
| Delante | el resto | |

Web (`sim-check`): andando, cabeza delante 89–94 % y a ti 6–11 %; parados, a ti 27–35 %.
Copia previa del asset: `Backups/ST_Companion_2026-11-28_1500_antes-mirada.uasset`.

### Panel de funciones en la web y Push to Unreal (28-11, tarde)

En FollowLab, el primer grupo es **AI features**: cada comportamiento con su interruptor, y el
tamaño del área de investigación (4 / 6 / 10 / 15 m). El simulador cambia al momento. El botón
**Push to Unreal** (encima del grupo) manda todo a `ST_Companion` y lo guarda:

- Estados: EyeContact, ComeOver, ShareAttention, RoamArea, WanderOff (apagado por defecto), IdleBreak.
- `Follow Leader` (WalkWithYou, ComeOver, EyeContact, ShareAttention, TalkingToYou): reacción,
  apartarse, no ponerse en tu camino/puertas, a tu lado al pasear, no correr si paseas, quedarse
  donde está; en WalkWithYou además la mirada al caminar y sus cuatro partes.
- `Look At` (EyeContact, ComeOver, TalkingToYou): apartar la mirada a ratos.
- `Wander` de RoamArea: radio, tiempos, señalar con la mirada, apartarse.
- Evaluador: radio de búsqueda, radio del área (+150), salir pronto, tiempos.

Un interruptor apagado manda el valor "apagado" (0 / false) aunque el deslizador diga otra cosa.
Después empuja los valores en vivo (`SetOverride`) para que ningún override viejo contradiga.
Por dentro: `UViperStateTreeEditLibrary::PushCompanionConfig(json)` → `ApplyCompanionConfig`
(estados por ruta, tasks por nombre dentro del estado, evaluador) + compilar + guardar. Tuvo que
entrar en la lista de Remote Control (`Config/DefaultRemoteControl.ini`), y también `SetOverride`,
que no estaba: el botón *Push every value* era rechazado igual. "Copy config" copia el JSON;
`node sim-check.js config [Param=valor...]` lo imprime.
Probado contra el editor: una variante (WanderOff on, sin reacción, área 4 m) → `11 changed,
0 errors; compiled OK ... saved`; y vuelta a los valores por defecto con el mismo botón.
Hace falta abrir la página desde disco (no desde https) y el editor con `WebControl.StartServer`.

### Investigar solo lo que ves (28-11, tarde)

RoamArea solo va a cosas que el jugador **ve**: dentro de `LeaderViewHalfAngle` 55° a cada lado
de donde apunta su cámara (`GetPlayerViewPoint`, ángulo plano) y sin nada en medio (trazo de
visibilidad); y el sitio donde ella se pondría también tiene que verse (a 1 m de altura). Lo que
queda a tu espalda espera a que te gires. Evaluador: `bOnlyFindsInLeaderView` (cuenta solo lo que
ves); `Wander` de RoamArea: `bOnlyInLeaderView`. Si falla, solo da por visto lo que ves.
En el panel de la web: "...only things you can see" y el ángulo; Push to Unreal lo manda.
El log de `wander | FIND` dice ahora a cuántos grados de tu vista estaba.
Web: con el filtro 7 de 8 elecciones dentro de tu vista; sin él, 2 de 8.
Copia previa del asset: `Backups/ST_Companion_2026-11-28_1630_antes-vista.uasset`.

### Batería de media hora en el juego (28-11, tarde)

`Tools/TestBench/battery.sh [prefijo]` juega 11 partidas seguidas (~28 min) con el mismo binario y
pasa `analyze_battery.py` por todos los logs. `RUNS="explore:160 sprint:155" bash battery.sh x`
para un subconjunto. Escenarios: walk, view, patrol, lookat, share, roam, explore (nuevo: deambula
a 150/300/450), stopgo (nuevo: anda y para, mirándola, a una pared o a una pista), sprint (nuevo:
corre a 600, vuelve hacia ella, pasea), loiter y plant (jugador por comandos ViperQ).
Comprobaciones por log: sin errores del StateTree; sin parpadeo de estados (más de 6 entradas a
Follow en 5 s); sin ráfagas de fallos al investigar; nunca la patrulla vieja ni suelo vacío; nunca
la misma cosa dos veces en 120 s; cada cosa dentro de tu vista; nunca más de 10 s a más de 15 m;
nunca atascada lejos de ti parado. Y cuenta cada comportamiento (miradas, apartarse, irse del
área, quedarse donde está, reacción, a tu lado...).

Primera pasada (`battery_bat.txt`): 9 de 11 limpias; en explore y sprint, ráfagas de 10-15 fallos
al investigar en 0,1 s con el jugador andando (seguía "asentado" los 0,3 s antes de notar que te
vas, la cosa estaba en tu camino, y el árbol reintenta 5 veces por fotograma). Además lo marcaba
como visto sin estar quieto. **Corregido**: si `Wander` no encuentra adónde ir, la investigación
queda en pausa 1,5 s (`BlockInvestigating`; el evaluador dice "nada que mirar" mientras) y solo
da por visto lo cercano si estás quieto. Segunda pasada de las cuatro con más movimiento
(`battery_bat2.txt`): **0 fallos**. Todas las funciones aparecen en el juego salvo ComeOver, que no
escribe log propio (se vio el 27-11 con `scenario_lookat`).

### Se acerca a mirar contigo (28-11, tarde)

Cuando te quedas mirando un **actor interactuable** (nunca una pared: ShareAttention solo empieza
con `LeaderFocusActor`), ella viene a tu lado a mirarlo contigo: a `JoinSideDistance` 160 de tu
costado (siempre fuera de tu espacio personal) y `JoinBackOffset` 30 por detrás, del lado en que
ya está, para no taparte. Si ya está a menos de `JoinNearEnough` 260 y lo ve, se queda y solo se
gira. `Follow Leader` de ShareAttention: `bJoinLeaderToLook` on, `bComeToRest` off,
`JoinFocusPoint ← LeaderFocusPoint`. El sitio se reaplica cada tick (el código de asentarse lo
borraría hasta 2,5 s de quieto). Web: igual, interruptor "...and comes to your side" en el panel
(Push lo manda, con `bComeToRest` contrario). Web: desde ~11 m termina a 1,96 m de ti.
Juego (`scenario_sharefar`, `battery_join.txt`, 0 fallos): `JOIN: coming to your right ... 816
away` → `already beside you (215)`; mirando una pared, ningún JOIN.
Copia previa del asset: `Backups/ST_Companion_2026-11-28_1730_antes-acercarse.uasset`.

### Siempre donde puedas verla, y sin quedarse tras un muro (28-11, noche)

Tres cosas vistas en la web (capturas del diseñador) y en el juego:

1. **Se quedaba detrás de un muro** sin llegar a su sitio junto a ti: el arranque compara la
   distancia en línea recta, y un sitio justo al otro lado del muro "ya estaba alcanzado". Ahora,
   con un muro entre ella y su sitio, cuenta la longitud del camino real (`GoalPathLength`,
   `GetPathLength` dos veces por segundo). Web: igual (y sigue la ruta, no apunta al muro).
2. **Al ir y volver sin avanzar** (12 m de un jugador quieto con 33 m de camino, `run_wall_sharefar`):
   con el camino real mucho más largo que la recta (más de 1,3 veces + 2 m) ya no tira hacia el
   punto más lejano en línea recta (un callejón sin salida); sigue la ruta. Es la "patología vieja"
   de atascos del punto 4 de Pendiente, al menos este caso.
3. **Siempre donde la puedas ver si te giras** (no hace falta en pantalla): cualquier sitio al que
   va - junto a algo que investiga o para mirar contigo - necesita un pasillo libre desde donde
   estás hasta ella (tres rayos, 35 cm a cada lado, no uno fino); si no, prueba otro: alrededor de
   la cosa en 8 direcciones, o a tu lado y luego más adelante (90, 60, 40, 25° de tu línea a la
   cosa). Puede estar detrás de ti. Lo que investiga, también cualquier cosa que verías al girarte.
   Parámetros (180 = todo alrededor; bajarlos la deja en pantalla): `LeaderViewHalfAngle`,
   `StandViewHalfAngle`/`StandViewClearance` (Wander), `JoinViewHalfAngle`/`JoinViewClearance`
   (Follow Leader). Panel de la web: "Wherever she goes, you can see her by turning".

`sim-check` añade el caso del muro ("a wall between you") y dice si la ves al final; su contador
de visitas contaba de más (el reloj de espera al pasar por cero) y está corregido.

4. **Iba y venía al mirar contigo** (`run_turn_patrol`: 19 veces "viene a mirar" en 2,5 min):
   llegaba a su sitio, se alejaba 3 m y volvía. ShareAttention se reinicia cada 3-6 s y elegía sitio
   de nuevo, y de camino seguía un punto "alcanzable en línea recta" que se quedaba viejo junto a una
   esquina. Ahora el sitio se guarda en el controlador (`SetJoinSpot`/`GetJoinSpot`: mismo sitio si
   sigues en el mismo lugar mirando lo mismo) y hacia un sitio propio con algo en medio va siempre
   por la ruta. Resultado (`battery_keep.txt`): una sola vez por cosa, **0 fallos** en 4 partidas.

Analizador: nueva comprobación "viene a mirar contigo como mucho 6 veces"; "nunca dos veces la misma
cosa" cuenta ahora las cosas a las que llegó (una elegida e interrumpida puede volver a elegirse);
el ángulo de vista vale 180 por defecto, como en el juego.

### Parada detrás de un muro estando tú quieto (29-11)

Captura y vídeo del diseñador: en *WalkWithYou*, tú quieto a un lado de un muro y ella al otro
("search"), sin moverse. Causas y arreglos:

- Su sitio junto a ti (PLANT, "se queda donde está", el empujón) no comprobaba que la vieras; la
  web además lo validaba desde ella y no desde ti. Ahora todos piden un pasillo libre desde donde
  estás (`LeaderSeesSpot`: tu cuerpo → su pecho, de cuerpo de ancho, **y** sus ojos → tú, que es lo
  que mide `bHasLineOfSightToLeader`). Si el sitio queda tapado más de 0,75 s (te has movido), elige
  otro (`follow | SPOT HIDDEN`). Web: igual, y con un muro entre ella y su sitio va por la ruta.
- Al investigar elegía un sitio que solo veía tu **cámara** (por encima del hombro), no tu cuerpo, y
  luego se quedaba haciendo pausas allí sin verte. Ahora el sitio tiene que verse también desde ti,
  IdleBreak (entrada y la transición desde WalkWithYou) pide `bHasLineOfSightToLeader`, y si al
  mirar algo te pierde de vista 1,5 s con tú quieto, lo deja y vuelve (`wander | OUT OF YOUR SIGHT`).
- `sim-check`: caso "you stand still, she is behind a wall" (termina a la vista). Analizador: nueva
  comprobación "fuera de tu vista con tú quieto más de 5 s".
Copia previa del asset: `Backups/ST_Companion_2026-11-29_1545_antes-idle-visible.uasset`.
Además, al ir a una pista llega a 25 cm del sitio comprobado (no 60: junto a una esquina 60 cm ya
es detrás del muro). Batería final (`battery_near.txt`, 6 partidas): el caso de "parada tras un muro"
ya no aparece. Quedan dos avisos del analizador que **no** son eso: (1) en `explore` el jugador
corre lejos y se para, y ella tarda ~8 s en llegar por un camino de 54 m (correcto; la
comprobación debería excluir cuando ella se está acercando); (2) en `walk`, con el jugador quieto,
ella corrió ~2 s **alejándose** de 2 a 9 m en modo "steer" y volvió (`run_near_walk`, 15.31.41).
Es un fallo de dirección al ir en línea recta, anterior a lo de hoy - probablemente la "excursión
intermitente" del punto 4 de Pendiente. Sin arreglar.

### Corría al revés y daba vueltas (30-11)

Las dos "patologías viejas" del punto 4 de Pendiente, encontradas con el log ampliado de
`follow | mode=steer` (`planted`, `join`, `clear`, `velVsGoal`, `steerVsGoal`) y el CSV
(`Viper.Companion.Csv 1`, ahora activo en los escenarios de la batería):

1. **Corría alejándose** (2-9 m con el jugador quieto, la "excursión"): al pasarse un paso de su
   sitio, el objetivo quedaba justo detrás, y el suavizado de la dirección mezclaba vectores
   (`VInterpTo` + normalizar): la mezcla de un rumbo con su opuesto devuelve el mismo rumbo, así
   que no se daba la vuelta nunca (`steerVsGoal=180`). Ahora gira el rumbo por ángulo
   (`FindDeltaAngleDegrees`), que a 180° elige un lado y da la vuelta. Web: igual. Resultado: muestras
   corriendo exactamente al revés, de 125 a 0 en 4 partidas.
2. **Vueltas en círculo** alrededor de su sitio (una cada 1,3 s a 45 cm, hasta 46 por partida):
   `DistanceToGoal` era 3D, y el objetivo está proyectado al navmesh (suelo) mientras ella es el
   centro de la cápsula, ~90 cm más arriba: nunca bajaba del margen de parada (55) y orbitaba a
   plena intención. Ahora es 2D. La web ya era 2D (por eso allí casi no pasaba).

Analizador: comprobación nueva "no dar vueltas con el jugador quieto" (a partir del CSV).
Resultado en el juego: vueltas por partida (CSV) de 36/5/12/46 a 1/0/1/0, y esas dos con el jugador
paseando; con el jugador quieto, 0. El sitio junto a una pista se comprueba también desde 40 cm a
cada lado (no acaba exacta en el punto) y la red "te pierde de vista en una pista" salta a 1 s.
Batería final (`battery_final.txt`, 6 partidas): **0 fallos**, 0 vueltas, máximo 2 s sin verte con
tú quieto. El punto 4 de Pendiente (excursión y atascos) queda resuelto en lo que se ha podido
reproducir.

### No quedarse clavada mientras esperas (30-11)

Antes, una vez mirado todo lo cercano, se quedaba en el mismo punto haciendo IdleBreak hasta que
te movías. Ahora, mientras sigas quieto (sin límite de tiempo, como pidió el diseñador):

1. **Busca más lejos**: con 6 s sin nada nuevo, el área crece a pasos (6 → 10,5 → 15 m:
   `FindSearchRadiusMax`, `FindSearchGrowAfter`, `FindSearchGrowStep` en el evaluador; salida
   `CurrentSearchRadius`, a la que están enlazados `MaxLeashFromLeader` y `WanderRadius` de RoamArea).
   Sigue la regla de siempre: solo lo que verías al girarte, y sitios donde la veas. Al irte, vuelve a 6 m.
2. **Se cambia de sitio**: sin nada que mirar, cada 8-15 s (`RelocateInterval` en Follow Leader)
   elige otro sitio a tu alrededor que veas, a 1,2 m o más del anterior (`follow | RELOCATE`).

Panel de la web: "looks further afield" (con hasta dónde y cada cuánto) y "Moves to another place by
you"; Push los manda. Batería (`battery_busy.txt`, 6 partidas): **0 fallos**; investiga 2-7 cosas
por partida (antes 1-4), busca más lejos 2-6 veces y se recoloca hasta 4.
Copia previa del asset: `Backups/ST_Companion_2026-11-30_1130_antes-buscar-mas.uasset`.

**No implementado (necesita assets):** pequeños movimientos (cambiar el peso, cruzar los brazos),
apoyarse o sentarse (animaciones y puntos en el nivel), comentar según cómo te mueves (voces),
sincronizar el paso (Animation Blueprint), guiar hacia un sitio (no hay momento en el juego en
que ella vaya delante).

### A tu lado al andar (30-11)

Queja: "cuando me muevo rara vez se pone a mi lado". Medido con el CSV (`beside.py` y `lag.py` en
el scratchpad): andando, ella iba 2-4 m por detrás de ti y a tu lado solo ~30 % del tiempo. Causas y
arreglos (C++ y web igual):

1. **No soltaba su sitio al arrancar.** El sitio elegido con el jugador quieto (`planted`) solo se
   soltaba al salir de `SettleLoiterRadius` (4 m): 1,3 s parada mientras te ibas. Nuevo en Follow
   Leader: `WalkOffSpeed` (150 cm/s) y `WalkOffTime` (0,6 s): andando seguido ese rato, suelta el
   sitio y arranca contigo (`AViperCompanionAIController::UpdateStayingPut`). Los pasitos cortos
   siguen sin arrastrarla.
2. **Arrancaba tarde.** Con sitio para ir a tu lado y tú andando, el margen de arranque baja de
   320 a 150 cm (parada 100).
3. **Cruzaba por detrás de ti.** El reloj del cambio de hombro (`SideSwapInterval`) corría también
   parados y saltaba al arrancar. Ahora al echar a andar el lado es el que ella ya ocupa, y el reloj
   solo corre andando.
4. **Tardaba en ponerse a tu altura.** Más de 1,5 m por detrás del hueco: hasta 2× tu velocidad
   (antes 1,6×); en el tramo final recorta 2 cm/s por cm (antes 1).
5. **Pasillos.** `SideBySideMinWidth` 400 → 300, y en pasillos estrechos el hueco de al lado se
   acerca (como mucho media anchura libre, mínimo 110 cm).

Arreglos de paso:
- **Vueltas con el jugador quieto** (5 en `run_beside_sprint`): arrancó apartándose (margen de parada 30) y
  el objetivo pasó a ser su sitio (55) sin actualizar el margen. Ahora el margen se ensancha, y además
  una red: cerca del objetivo y yendo a más de 60° de él durante 0,8 s = ha llegado (`follow | ORBIT`).
- **Escondida tras una esquina en un pasillo estrecho** (18 s en `run_beside6_stopgo`):
  `PickStandingSpot` no encontraba sitio ancho y visible y se quedaba en el hueco tapado. Plan B
  `PickVisibleOnWayToLeader`: por el camino de navegación hacia ti, el primer punto fuera de tu
  espacio personal desde el que la ves (`follow | NOWHERE ROOMY`). Si falla, reintenta cada 0,5 s.
- Analizador: "atascada lejos" ya no cuenta el tiempo investigando (Wander), porque la búsqueda
  ampliada la lleva a pistas a 12 m a propósito.

Resultado (`battery_beside2` antes → `battery_beside6`/`battery_beside7` después; varía bastante entre
partidas porque el piloto es aleatorio):

| partida | a tu lado antes | después (6 / 7) | justo detrás antes → después |
|---|---|---|---|
| walk | 28 % | 42 / 34 % | 38 → 25 / 19 % |
| explore | 33 % | 39 / 22 %* | 31 → 23 / 28 % |
| stopgo | 32 % | 34 / 42 % | 28 → 20 / 22 % |
| sprint | 32 % | 47 / 33 % | 15 → 26 / 28 % |

\* explore 7 tuvo pocas muestras andando (439). Batería 7: 7 partidas, **0 fallos** con el analizador
corregido, 0 vueltas, máximo 3 s sin verte estando tú quieto. Sigue sin estar a tu lado en paseos
muy cortos (< 2 s): arrancar le cuesta ~0,5 s (tiempo de reacción 0,35 s + aceleración).

## 4. Pendiente

1. ~~Cablear `ST_Companion`~~ **Hecho el 27-11** por MCP (sección 5). Probado una vez en juego
   (`run_st_wired_playas.log`, piloto IA): con el jugador quieto sin mirarla, `settled=1` a los
   ~10 s y desde ahí 9 paseos seguidos `wander | ENTER ... (anchored)` a 500-680 cm del ancla,
   sin errores del StateTree.
   **ComeOver / EyeContact** (`scenario_lookat.txt`, `run_st_look1..4.log`): el piloto la mira a
   los 60 s durante 30 s y a los 95 s mira a una pista.
   - Desde 575 cm: `notices` a ~1 s; *WanderOff* hasta `looked>3`; *ComeOver* (form 230, run
     300) la trae de 867 a 299 cm; *EyeContact* la para y la gira hacia ti, y se queda.
   - Desde 424 cm: *EyeContact* directo.
   - Desde 493 cm: hueco 450-500 con `looked<3` → la recoge *WalkWithYou* a **449 cm/s**
     (corriendo) hasta entrar en *EyeContact*. Es el silbato que queríamos evitar.
     **Arreglado el 27-11**: *EyeContact* entra hasta `Dist < 500` (y la transición espejo de
     *WalkWithYou* también), así que encaja con `ComeOver > 500`. Copia previa:
     `Backups/ST_Companion_2026-11-27_2334_cableado.uasset`. Repetido 3 veces
     (`run_st_look5..7`): todo bien, pero las tres empezaron a 201/422/429 cm, **ninguna cayó en
     la franja 450-500**, así que ese caso concreto sigue sin verse en juego.
   - Al apartar la vista: `notices=0` en el acto y vuelve a *RoamArea* (anclada).
   `ViperAfter <s> <cmd con | por espacios>` y `ViperPilotLook <nombre> [segundos]` son los
   añadidos que lo hacen posible (-ExecCmds dispara todo a la vez).
   **Ojo**: `InitMap` tiene **dos** compañeras (`BP_Companion_C_1` puesta a mano y `_C_2` del
   toolset). La que no se recluta llena el log de `idlebreak | ENTER` que no son de Marci.
   Copia del asset anterior: `D:/Multiplayer_GAS/Backups/ST_Companion_2026-11-27_2254.uasset`.
2. ~~Nada está commiteado.~~ Commiteado y mergeado en `main` el 28-11 (PR #1). Lo de después
   (atención compartida y "más humano") en la rama `companion-humano` (f0d4b2a), sin mergear.
3. La disposición nueva de la web **no se ha visto renderizada** (el panel del navegador pide
   iniciar sesión). Si algo está descolocado, es ahí.
4. Dos patologías viejas del acompañante, sin diagnosticar: una excursión intermitente de unos
   50 m y atascos, una de cada tres ejecuciones, también en la versión de referencia.

---

## 5. Abrir el editor y editar `ST_Companion` desde fuera

Recuperado de la conversación anterior (26-11), donde se usó y funcionó.

### Abrir el editor y esperar a que responda
```bash
powershell -NoProfile -Command "Start-Process -FilePath 'D:\UnrealEngine_5.8_EpicGames\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe' -ArgumentList '\"D:\Multiplayer_GAS\Multiplayer_GAS\Multiplayer_GAS.uproject\"', '-ExecCmds=\"ModelContextProtocol.StartServer, WebControl.StartServer\"'"
# esperar a que escuche el puerto 8000 (MCP) o 30010 (Remote Control), ~15-60 s
for i in $(seq 1 70); do powershell -NoProfile -Command "if (Get-NetTCPConnection -LocalPort 8000 -State Listen -ErrorAction SilentlyContinue) { exit 0 } else { exit 1 }" && break; sleep 5; done
```
Para compilar hay que **cerrarlo** antes (Live Coding). Cerrar solo el de este proyecto:
`Get-CimInstance Win32_Process -Filter "Name='UnrealEditor.exe'"` filtrando `CommandLine -like '*Multiplayer_GAS.uproject*'`,
nunca `taskkill /IM UnrealEditor.exe` a ciegas (cierra también otros proyectos abiertos).

### Editar el StateTree por MCP
No con el `StateTreeToolset` (solo lectura), sino con dos herramientas genéricas del motor:

- `editor_toolset.toolsets.object.ObjectTools` → `get_properties` / `set_properties` sobre los
  **subobjetos** del asset.
- `editor_toolset.toolsets.programmatic.ProgrammaticToolset` → `execute_tool_script`: un script
  Python con `def run()` que llama a `execute_tool(NOMBRE, json)` muchas veces en una sola petición.
- Al final, `editor_toolset.toolsets.asset.AssetTools` → `save_assets(["/Game/AI/ST_Companion"])`.

Rutas: `/Game/AI/ST_Companion.ST_Companion:StateTreeEditorData_0` es la raíz (ahí viven los
`Evaluators`); los estados cuelgan como `...StateTreeEditorData_0.StateTreeState_0` (Root)
`.StateTreeState_4` (...) `.StateTreeState_8` (Eye Contact). Cada estado tiene `Name`, `Children`,
`EnterConditions`, `Tasks`, `Transitions`. Lo primero es siempre volcar el árbol y sacar el mapa
nombre → ruta, porque los números no dicen qué estado es.

Patrón que funcionó (leer → modificar el JSON → escribir → releer para verificar):
```python
import json
GET = "editor_toolset.toolsets.object.ObjectTools.get_properties"
SET = "editor_toolset.toolsets.object.ObjectTools.set_properties"
EYE = "/Game/AI/ST_Companion.ST_Companion:StateTreeEditorData_0.StateTreeState_0.StateTreeState_4.StateTreeState_8"

def props(path, names):
    return json.loads(execute_tool(GET, json.dumps({"instance": {"refPath": path}, "properties": names}))["returnValue"])

def setprops(path, values):
    return execute_tool(SET, json.dumps({"instance": {"refPath": path}, "values": json.dumps(values)}))

def run():
    data = props(EYE, ["Tasks"])
    for t in data["Tasks"]:
        if "IdleBreak" in t["node"]["_structType"]:
            t["instance"]["stopTime"] = 1.5
    setprops(EYE, data)
    return props(EYE, ["Tasks"])   # releer: lo que cuenta es lo que quedó
```

**Hecho así y verificado:** parámetros de tasks (`stopTime`, `formationDistance`, `bComeToRest`...),
umbrales de las `EnterConditions` existentes (p. ej. `Greater 12 → 4`, `Less 0.35 → 0.6`) y
parámetros del evaluador (`eyeContactAngle` 25, `eyeContactTolerance` 3).

**Lo que `ObjectTools` NO puede:** bindings (qué variable lee una condición o una task:
`EditorBindings` no se lee por esa vía), crear estados, tocar transiciones con sentido.

### Estructura y bindings: `ViperStateTreeTools` (27-11)

C++ `UViperStateTreeEditLibrary` (módulo `Multiplayer_GASEditor`) + toolset MCP
`viper_map_toolset.toolsets.viper_statetree.ViperStateTreeTools`. Estados por ruta de nombres
(`Root/Follow/EyeContact`); cada llamada devuelve un informe, y un fallo empieza por `ERROR:`.
Todo es transacción de editor (Ctrl+Z). No guarda: `compile_state_tree` y luego `save_assets`.

| Tool | Qué hace |
|---|---|
| `describe_state_tree` | JSON con estados, condiciones (valores **y a qué están ligadas**), tasks, transiciones |
| `duplicate_state` | copia un estado con tasks, transiciones y **sus bindings**, IDs nuevos, en la posición que digas |
| `clear_enter_conditions` / `clear_transitions` | vacía, quitando también sus bindings |
| `add_bool_enter_condition` / `add_float_enter_condition` | condición ya ligada a una salida del evaluador |
| `add_transition` + `add_bool/float_transition_condition` | "ir a estado" con condiciones ligadas |
| `bind_to_evaluator` | re-liga una entrada (`Condition`, `Task` o `Transition[N]`) a otra salida |
| `compile_state_tree` | compila y devuelve los mensajes del compilador |

**Por qué hacen falta transiciones**: un estado en marcha (p. ej. *WalkWithYou*, cuya task no
termina) solo cede el control por sus transiciones `OnTick → Follow`, que repiten las condiciones
de entrada de los hermanos de más prioridad. Un estado nuevo sin su transición en *WalkWithYou*
no se elegiría nunca.

### Cómo quedó `Root/Follow` (por prioridad)

| Estado | Entra si | Sale (OnTick → Follow) si |
|---|---|---|
| TalkingToYou | IsSpeaking | !IsSpeaking |
| **ComeOver** (nuevo, copia de WalkWithYou) | NoticesMe & TimeLookedAt>3 & Dist>500 | !NoticesMe, o Dist<300 |
| EyeContact | **NoticesMe** (antes LooksAtMe) & !Moving, **a cualquier distancia** | **!NoticesMe**; o NoticesMe & TimeLookedAt>3 & Dist>500 (→ ComeOver) |
| **ShareAttention** (nuevo, copia de EyeContact) | Studying & !NoticesMe & !Moving | !Studying, NoticesMe o Moving; y al terminar |
| **RoamArea** (nuevo, copia de WanderOff) | Settled & !NoticesMe | !Settled, NoticesMe o **Studying**; y al terminar |
| WanderOff | sin cambios | sin cambios |
| IdleBreak | sin cambios | sin cambios |
| WalkWithYou | — | + las de ComeOver y RoamArea; la de EyeContact es NoticesMe & !Moving (sin distancia) |

ComeOver: FollowLeader con `FormationDistance` 230, `SettleStart/Stop` 140/110, `RunSpeed` 300,
`bComeToRest` off. RoamArea: Wander con `LeashCentre ← LeaderAnchor`, `WanderRadius` 750,
`MaxLeashFromLeader` 750, `WanderSpeed` 170, `DwellTime` 2.5.

Trampas: `run()` de `execute_tool_script` tiene que devolver un dict, no una lista. En C++, los
nombres `Error` y `MakeError` chocan con símbolos del motor (`TValueOrError`).

---

## 6. Diffs

Cada cambio tiene su `.htm` en `D:/Multiplayer_GAS/Diffs/<fecha>_<tema>/changes.htm`.
Los de hoy, por orden: `investigar-por-su-cuenta`, `editor-de-mapa`, `colisiones-y-mover`,
`pathfinding-en-la-web`, `mirada-al-pararse`, `laberintos-y-export`, `toolset-para-el-editor`,
`suelo-foso-y-piloto`, `piloto-ia`, `piloto-jugador`, `piloto-tour`,
`modos-de-juego-y-portapapeles`, `push-a-unreal`.
