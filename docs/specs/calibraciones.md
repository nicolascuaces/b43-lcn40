# Especificación: calibraciones de la PHY LCN40 (borrador 0)

Estado: borrador 0 (2026-12-10). Fuentes: la traza mmiotrace `carga1` de la Pavilion (radio 2065 rev 0, cristal de 20 MHz, canal 1),
la estructura de `wlc_lcn40phy_calib_modes` en `wl.o` (es símbolo con nombre) y la comparación con el driver libre brcmsmac
(`phy_lcn.c`, GPL), que sirve de hermana abierta.

Regla clean room: texto propio. No hay código descompilado ni contenido de las tablas de Broadcom. Los valores de comandos que se
citan coinciden con los del código GPL de brcmsmac, y por eso se pueden nombrar.

## Cuándo ocurren

- **Durante `ip link up`, dentro del init de la PHY** (`specs/phy-init.md`, paso 13 → `specs/chanspec.md`, paso 11): una calibración
  completa en el canal inicial. En la traza dura ~80 ms (de 410,817 a 410,897 s).
- **No ocurren en el escaneo.** En los 13 cambios de canal del escaneo no aparece ni un comando de calibración (PHY 0x451):
  `wl` cambia de canal sin calibrar durante el escaneo. (Hipótesis: es la rama "no se puede calibrar → aplicar la calibración guardada de
  la banda" de chanspec 11. Pendiente confirmar qué la activa.)
- La calibración RC del filtro (phy-init, paso 11) es aparte y anterior: ~2 ms.

## Cuándo calibra: confirmado con la traza `canal11` (asociación a un AP en el canal 11)

- **Al arrancar `wpa_supplicant`**, `wl` reinicia la PHY entera (init completo y calibración otra vez en el canal 1).
- **Al ir al canal del AP para asociarse** (canal 11, antes de la autenticación): calibración **completa** en el canal 11, con la
  misma estructura que en el canal 1 (6 comandos IQ/LO, ~30 iteraciones de PAPD, ~130 ms). Los coeficientes resultantes cambian
  un poco respecto a los del canal 1, como cabe esperar.
- **Al volver al canal 11 tras el segundo escaneo**: **no calibra, restaura.** No hay comandos 0x451; solo reescribe unas pocas
  entradas de las tablas 7, 0 y 0x7D/0x80 (~3700 operaciones). Confirma la rama "mismo canal que la última calibración → restaurar"
  de chanspec, paso 11.
- **Conectado 60 s: ninguna calibración.** La actividad periódica es:
  - un grupo de escrituras PHY 0x472, 0x432, 0xA57, 0xA00, 0x44A y 0x440 que se repite 42 veces (≈ cada 1,4 s); son los mismos
    registros que toca el paso de ACI del init. Es la mitigación de interferencias del vigilante (confirmado el 2026-12-12,
    `specs/potencia-tx.md`);
  - PHY 0x4A4 (índice del lazo de potencia TX) cada pocos segundos (0xF094–0xF0A6).
  Si hay recalibración periódica, su periodo es de más de 60 s.

## Recalibración periódica (traza `conectado150`, 150 s asociado en el canal 11)

- **Una calibración periódica 122,7 s después de la última** (la de la asociación). No hay cambio de canal: no se reescriben
  Radio 0x84/0x85.
- Mismo esquema que la completa: 6 comandos IQ/LO + PAPD con sondeo de 0x676 (~20 000 operaciones frente a ~27 000; algo más corta).
- El periodo cuadra con el temporizador "glacial" de 120 s que brcmsmac usa para la recalibración de LCN
  (`PHY_SW_TIMER_GLACIAL` en `phy_int.h`; el watchdog va en ticks de 1 s, por eso ~122 s). Interpretación (alta): el watchdog
  (`pi_fptr` +0x100) llama a `calib_modes` cuando han pasado ≥120 s desde la última calibración.
- Entre calibraciones, solo la actividad de fondo ya descrita (grupo ACI/ruido ~1,4 s y PHY 0x4A4).

## Orden observado (calibración completa, canal 1)

1. **Calibración TX IQ/LO con el motor de calibración de la PHY** (~22 ms).
   - Activa el motor: PHY 0x453 = 0x0AA9 y luego bit 15 = 1 (0x8AA9).
   - Seis comandos, cada uno escribiendo primero PHY 0x452 (parámetros) y luego PHY 0x451 (comando con bit 15 = arrancar). Después se
     sondea PHY 0x451 hasta que el bit 15 baja (~25 lecturas, ~3 ms por comando).
   - Secuencia de comandos 0x8434, 0x8334, 0x8084, 0x8267, 0x8056, 0x8234 con parámetros 0x7A97 ×3, 0x7A87 ×2, 0x7B97.
     **Idéntica a `commands_fullcal` / `command_nums_fullcal` de `wlc_lcnphy_tx_iqlo_cal` en brcmsmac.** La implementación de
     brcmsmac sirve casi tal cual para LCN40 en este punto.
   - Entre comandos lee y reescribe la tabla de PHY 0 (IQLOCAL, 11 entradas desde el offset 0x60 → 0x40), igual que brcmsmac.
   - Al final: PHY 0x453 = 0x0AA9 → 0.
2. **Copia de los resultados a la tabla de control de potencia TX** (tabla de PHY 7, TXPWRCTL): escribe los 128 coeficientes IQ
   (offset 320 = 0x140) y los 128 de LO (offset 448 = 0x1C0), uno por índice de potencia. Son los mismos offsets que
   `LCNPHY_TX_PWR_CTRL_IQ_OFFSET`/`_LO_OFFSET` de brcmsmac.
3. **PAPD (predistorsión del amplificador)** (~62 ms, de 410,833 a 410,896 s):
   - Unas 28 iteraciones. En cada una se reescribe entera la tabla de PHY 0x18 (PAPDCOMPDELTATBL, 64 entradas; mismo ID y tamaño que en
     brcmsmac: `LCNPHY_TBL_ID_PAPDCOMPDELTATBL`, `PHY_PAPD_EPS_TBL_SIZE_LCNPHY`).
   - Cada iteración sondea PHY 0x676, que **no existe en brcmsmac LCN**: es un registro propio de LCN40 (lo usan
     `calib_modes` y otras cuatro funciones LCN40 sin nombre). Interpretación (media): estado/fin de la medición del bucle de PAPD.
   - Hay muchos accesos de radio leer-modificar-escribir a 0x42, 0xC8, 0xCD, 0x21, 0x24 y 0xC7 (encendido del lazo de realimentación TX→RX).
   - Al final vuelve a escribir las 128 entradas IQ/LO de la tabla 7.
4. **Fin:** el init de la PHY sigue con el pulso PHY 0x44A = 5 → 0 (phy-init, paso 14).

## Estructura de `wlc_lcn40phy_calib_modes` (de `wl.o`, solo el orden de llamadas)

Modo sordo (`deaf_mode`) → sensor de temperatura → [TX IQ/LO] → … → tono de TX y bucle de medición de TSSI con ajuste del índice de
potencia → fin del tono → rutina con sondeo de 0x676 → restaurar índice de potencia → salir del modo sordo. Falta asignar cada bloque
de la traza a cada llamada (las funciones internas no tienen nombre).

## Pendiente

- Asignar los bloques 1–3 a las subrutinas sin nombre de `calib_modes` (<addr>, <addr>, <addr>, <addr> usan 0x676).
- ~~Calibración en otro canal~~ → hecho (canal 11, `canal11`).
- Qué decide "calibrar o restaurar" en el escaneo: el escaneo no calibra en ningún canal, ni siquiera en uno nuevo. Debe de haber
  un indicador de "visita de escaneo" en el cambio de canal (por localizar en `chanspec_set`, paso 11).
- ~~Calibraciones periódicas~~ → **sí hay: cada ~120 s** (traza `conectado150`, ver arriba).
