# Ignition para Game Boy Advance

Adaptación de **Ignition** (Unique Development Studios, 1997) para Game Boy Advance por **SeCaVa**. Compite contra cinco rivales en los siete circuitos del juego de PC, desde Moosejaw Falls hasta Tokyo Bullet, con la física, los rivales y los menús lo más cerca posible del original.

| Menú principal | Garaje | Salida en Canadá |
|:---:|:---:|:---:|
| ![Menú principal](docs/menu.png) | ![Selección de coche](docs/garaje.png) | ![Salida con seis coches](docs/salida.png) |

**Necesitas tu copia instalada de Ignition para PC y la imagen de su CD en formato CUE/BIN.** El generador crea la ROM en tu equipo a partir de ella. Aquí no se distribuyen la ROM ni los archivos del juego.

[Descargar la última versión](https://github.com/SeCaVa/ignition-gba-port/releases/latest) · [Generar la ROM](#generar-la-rom-en-windows) · [Controles](#controles) · [Trucos](#trucos)

## Modos de juego

| Modo | Objetivo |
|---|---|
| Campeonato | Suma puntos en las copas Novato, Amateur, Pro y Espejo. Puedes reanudar la copa tras cada carrera y tienes tres reinicios por carrera. |
| Carrera única | Elige un coche y un circuito desbloqueados para competir contra cinco rivales. |
| Tiempo | Completa tres vueltas e intenta superar a tu fantasma. Se guarda uno por circuito. |
| Persecución | Evita el último puesto en cada eliminación hasta quedarte solo. |

Empiezas con cinco circuitos. Gana Novato para abrir Islandia y Amateur para abrir Japón. La victoria en Pro desbloquea Espejo. Al ganar Espejo consigues el coche IGN.

El port incluye los once coches, rutas alternativas, saltos y obstáculos móviles como el tren de Canadá. La intro, la música del CD y los efectos de sonido se convierten al generar la ROM.

## Generar la ROM en Windows

1. Instala Python 3 de 64 bits con pip y comprueba que funciona el comando `python`.
2. Descarga el ZIP de la [última versión](https://github.com/SeCaVa/ignition-gba-port/releases/latest) y extráelo en una copia de tu instalación del juego. La carpeta `gba` debe quedar junto a `Ign_win.exe`, `CARS`, `LEVELS`, `GENERAL`, `Baltazar`, `fonts`, `Pokal.pic`, el CUE y todos los BIN del CD.
3. Ejecuta `gba\Crear-Ignition.cmd`. La primera vez necesita conexión para descargar el compilador de ARM, cuya huella se comprueba, y los paquetes de Python.

La ROM, de 32 MiB, aparece en `gba\renderer\Ignition.gba`. Si ya existe una ROM o una partida con ese nombre, se añade un número. Para seguir una partida anterior, copia tu archivo `.sav` con el mismo nombre que la ROM nueva y guarda antes una copia de seguridad.

Si descargas el código en lugar del ZIP de la versión, renombra a `gba` la carpeta que contiene `Crear-Ignition.cmd`.

## Controles

| Botón | En carrera |
|---|---|
| ← / → | Girar |
| A | Acelerar |
| B | Frenar y dar marcha atrás |
| ↑ | Usar el turbo cargado |
| ↓ | Mirar atrás mientras se mantiene |
| L / R | Acercar o alejar la cámara. Con cambio manual, bajar o subir de marcha |
| L + R | Volver al último tramo registrado sin detener el reloj |
| Start | Pausar |
| Select en pausa | Mostrar u ocultar el minimapa, salvo en Persecución |

Para elegir entre cambio automático y manual, entra en **Controles** desde el menú principal y pulsa Select.

Para una salida rápida, pulsa **A + ↑** cuando se encienda la luz verde.

## Trucos

En el menú principal, donde aparece **Un jugador**, pulsa y suelta cada botón por separado. El sonido de selección confirma el truco.

| Efecto | Botones | Código de PC |
|---|---|---|
| Todos los coches, pistas, copas y dificultades | ↑ ↑ ↓ ↓ ← → ← → B A | Exclusivo del port |
| Todos los coches | L R L R A | slasktratt |
| Todas las pistas | L R L R B | surmule |
| Estirar a los rivales | L R L R ↑ | banarne |
| Aplastar a los rivales | L R L R ↓ | strings |
| Mostrar solo tus ruedas | L R L R ← | skunk |
| Giro continuo y reflejos alternos de la carrera | L R L R → | filmjok |

Durante la carrera, pulsa **L R L R L R** para bajar la cámara (svinpole). Repite un truco visual para quitarlo.

Los tres primeros trucos suspenden el guardado hasta que reinicies la ROM. Al reiniciar vuelves a tu partida anterior.

## Estado

El juego va entre 25 y 31 FPS de media según el circuito, medido en emulador. Falta comprobar la fluidez, el audio y el guardado en una consola real.

## Licencia

El código se publica con licencia [GPL-3.0](COPYING). La física está adaptada de la reconstrucción en C de [xesf/ignition](https://github.com/xesf/ignition). Ignition y sus archivos pertenecen a sus propietarios.

## Apoya el proyecto

- Ko-fi: https://ko-fi.com/secava
- Patreon: https://www.patreon.com/secava
- GitHub Sponsors: https://github.com/sponsors/SeCaVa
