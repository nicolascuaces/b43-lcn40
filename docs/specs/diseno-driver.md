# Diseño del driver LCN40 (F4/F5)

Estado: decisión tomada el 2026-12-10, después del hito F3.

## Tres piezas

1. **Núcleo portable del PHY** (`f3/b43/lcn40/`, C sin dependencias de Linux). Contiene el init del PHY, el cambio de canal, la calibración RC
   y, más adelante, las calibraciones de TX, escrito **solo a partir de `specs/`**. Accede al hardware mediante una tabla de funciones
   (leer/escribir PHY, leer/escribir radio, escribir tablas de PHY, esperar) que pone el sistema operativo.
   - En Linux, la pega `phy_lcn40.c` de b43 conecta esas funciones con `b43_phy_*` y `b43_radio_*`.
   - En macOS (F8), la misma pieza servirá con otra pega. Es el motivo principal para separarlo.
2. **Datos de Broadcom en un archivo de firmware privado** (`b43/lcn40phy_rev3.fw`). Ahí van las listas de registros, las tablas de PHY,
   la tabla de radio por defecto, la tabla de canales y las listas por canal. Igual que el ucode y las initvals: se extraen localmente
   de `wl.o` con un script propio (`scripts/extraer_phy_lcn40.py`), y nunca se redistribuyen ni se copian en el código.
   El script solo contiene direcciones y formatos, sin datos de Broadcom. Comprueba el md5 de `wl.o`, como hace b43-fwcutter.
3. **Verificador offline**: un programa de usuario que compila el núcleo portable con un modelo de registros y compara las escrituras
   que produce con la traza `carga1` de wl. Así se depura sin la Pavilion. La Pavilion solo se usa para confirmar.

## Primer objetivo con hardware (F4a)

Init del PHY + cambio de canal en 2,4 GHz / 20 MHz + calibración RC, **sin calibraciones de TX**. ✔ **Logrado el 2026-12-10** (41 redes en un escaneo pasivo, con el núcleo). Prueba: `iw dev wlan0 scan passive`
(sin transmitir). Éxito: b43 recibe balizas de las redes cercanas.

F4b (TX y asociación WPA) ✔ **logrado el 2026-12-10**, con los sustitutos de potencia y calibración (`specs/potencia-tx.md`).

## Argumento en contra (registrado)

- Es más trabajo que una «reproducción» de la traza (repetir las escrituras de wl tal cual), que daría antes una prueba de recepción.
  Pero esa reproducción sería código para tirar, y no serviría ni para publicar ni para macOS. Si el verificador offline no basta para
  encontrar los fallos, se puede reconsiderar una reproducción parcial como diagnóstico.
- Depender de un archivo extraído de `wl.o` ata el driver a esa versión de wl (6.30.223.271). Es la misma situación que con el ucode.

## Reproducción como diagnóstico (añadido el 2026-12-10)

Antes de la primera prueba F4a se añadió al `.fw` una **reproducción** de las escrituras que wl hizo en `carga1` (init completa y cada
cambio de canal del escaneo), y a b43 el parámetro `lcn40_replay=1` para usarla en lugar del núcleo. No sustituye al núcleo: la prueba
por defecto es con el núcleo, y la reproducción solo se usa si el escaneo no ve redes, para saber si el fallo está en nuestra init de la
PHY (la reproducción sí recibe) o fuera de ella (MAC, DMA, ruta de RX: tampoco recibe).
Desde el 2026-12-11 el núcleo ya no toma ningún tramo de la reproducción: la init, la calibración de TX completa (IQ/LO, TSSI en
reposo y PAPD) y los cambios de canal son propios. La potencia por tasa se calcula desde la SPROM; del `.fw` solo salen los límites
regulatorios de cada canal (objetos 0x31000+, datos de la placa reconstruidos de la traza; ver `specs/potencia-tx.md`).

Verificación completa: `python -I scripts/verificar_todo.py` compara la init, la reproducción y los 13 canales del escaneo con wl. El
modelo de registros del verificador retiene la mitad alta de una entrada de tabla al leer la baja, igual que el hardware (antes servía
la de la entrada siguiente). En los canales compara también la secuencia de escrituras (`scripts/comparar_escrituras.py`, alineada con
difflib). Para eso, `verificar --colas ref.tsv` recarga las lecturas de los registros volátiles antes del primer canal, porque sin esa
recarga llegarían desalineadas cuando la init no hace las mismas lecturas que wl. Las entradas de tabla que escribe el propio hardware
(resultados de la calibración) también son volátiles: sus lecturas salen de la traza y el estado final no las compara.

- **Argumento en contra:** la reproducción son datos medidos de un solo equipo (cristal, placa, temperatura). En otra placa podría
  programar valores incorrectos, y si queda como salida fácil se corre el riesgo de no terminar el núcleo. Por eso solo es diagnóstico,
  se activa a mano, y los sustitutos están marcados en el código para reemplazarlos.

## Estado del verificador (2026-12-10)

- Modo reproducción contra la traza (desde el encendido de la radio hasta el escaneo): **0 diferencias**. Esto valida el modelo, el motor
  y la comparación.
- Núcleo: tras la init y tras cada uno de los 13 cambios de canal del escaneo, las diferencias restantes son registros y tablas que wl solo
  escribe en las calibraciones de TX (PHY 0x452–0x453, 0x503, 0x53E, 0x59A–0x59D, 0x640–0x642, 0x670–0x6CE, 0x86C, 0x93D, 0x4A7, 0x4A8,
  0x4B5, 0x6A6 y las tablas 0, 7, 21 y 24), más 0x6D1 bit 2, que wl borra al restaurar la calibración en cada canal. Ninguna es de RX.

## Formato de `lcn40phy_rev3.fw` (propio, 2026-12-10)

Cabecera con magia y versión, seguida de entradas (tipo, clave y longitud real), cada una rellenada hasta 4 bytes. Tipos:
listas de operaciones (clave = posición en `.rodata` de wl, 0x10000 + canal para las listas por canal), tablas de PHY, tabla de radio
por defecto, tabla de canales, bloques de bytes (tablas de coeficientes y juegos de valores) y reproducciones.
Una reproducción es una secuencia de pares (operación, valor) de 16 bits. Operaciones: escritura de PHY, lectura de 0x456 (avanza el
puntero de tabla), escritura de radio, espera en µs y escritura de SHM.
El extractor (`scripts/extraer_phy_lcn40.py`) recibe `wl.o`, el catálogo de listas y, para las reproducciones, la traza. Sale con
chmod 600 y nunca se publica.
