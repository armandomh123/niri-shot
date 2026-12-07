# Niri Shot

Herramienta de capturas de pantalla **nativa para Niri**: una superficie
`wlr-layer-shell` en la capa `overlay`, no una ventana XDG. Por eso no tiene
animación de apertura de ventana, no entra en el tiling ni en la cadena de foco
de los workspaces, y **funciona desde el overview de Niri** capturando lo que se
ve en pantalla en ese momento.

## Funciones

- Selección de área arrastrando.
- El área se puede **mover** arrastrando desde dentro y **redimensionar** desde
  bordes o esquinas (también con las flechas: 1 px, Shift: 10 px).
- Mover o redimensionar el área **no mueve las anotaciones**: quedan ancladas a
  la captura. La barra no tiene botón para activar el área: ese es el estado por
  defecto, y se vuelve a él deseleccionando la herramienta activa.
- Etiqueta en vivo con los **píxeles que abarca** (`640 × 480 px`).
- Anotaciones: **rectángulos, líneas, flechas y texto**.
- El texto se escribe directamente sobre la captura, con acentos (compose) y
  tamaño ajustable; `Enter` lo confirma y `Esc` lo cancela.
- **Deshacer / rehacer** para lo que se añade o se borra.
- **Paleta de colores** (también tecla `C`, Shift+C hacia atrás).
- Grosor de línea / tamaño de texto ajustables con `[` `]` o la rueda.
- Guarda el PNG y lo copia al portapapeles con `wl-copy`.
- Captura por `wlr-screencopy` (shm), igual que `grim`.
- Una sola instancia a la vez (lock en `$XDG_RUNTIME_DIR`).

## Atajo

La configuración de Niri ya tiene el atajo en
`~/.config/niri/cfg/keybinds.kdl`:

```kdl
Mod+Shift+S  hotkey-overlay-title="Captura: Niri Shot (área + anotaciones)" { spawn "niri-shot"; }
```

Tras instalar el binario, `Mod+Shift+S` abre Niri Shot. Si cambias de nombre el
ejecutable, actualiza esa línea y recarga con `niri msg action reload-config`.

## Uso

| Entrada | Acción |
|---|---|
| Arrastrar | Crear el área / moverla desde dentro |
| Bordes y esquinas | Redimensionar el área |
| Flechas / Shift+Flechas | Mover el área 1 px / 10 px |
| `1` `V` | Herramienta mover |
| `2` `R` | Rectángulo |
| `3` `L` | Línea |
| `4` `A` | Flecha |
| `5` `T` | Texto |
| `Tab` / Shift+Tab | Cambiar de herramienta |
| `C` / Shift+C | Siguiente / anterior color |
| Rueda, `[` `]` | Grosor de línea / tamaño de texto |
| `Ctrl+Z` | Deshacer |
| `Ctrl+Shift+Z` o `Ctrl+Y` | Rehacer |
| `Retroceso` / `Supr` / `E` | Borrar la última anotación (con deshacer) |
| `Ctrl+A` | Seleccionar toda la pantalla |
| `Enter` | Guardar y copiar |
| `Ctrl+C` | Guardar y copiar |
| `Ctrl+S` | Guardar sin copiar |
| `Esc` | Cancelar el arrastre / el texto / salir |
| Clic derecho | Cancelar el arrastre / el texto / salir |

Al escribir texto: `Enter` confirma, `Esc` cancela, `Retroceso` borra el último
carácter y `[` `]` cambian el tamaño de la fuente.

Las capturas van a `~/Pictures/Screenshots` por defecto, con nombre
`niri-shot-AAAAMMDD-HHMMSS.png`. Se puede cambiar con `--output-dir` o la
variable `NIRI_SHOT_DIR`.

## Dependencias

En Arch/CachyOS:

```sh
sudo pacman -S --needed base-devel wayland wayland-protocols cairo libxkbcommon wl-clipboard
```

`wayland-cursor` viene con `wayland`; `libpng` lo arrastra Cairo. Para las
notificaciones se usa `notify-send` si está disponible (opcional).

## Compilar e instalar

```sh
make
make install    # ~/.local/bin/niri-shot + entrada .desktop
```

El binario es un ejecutable C único; no hay runtime de ningún lenguaje extra.

## CLI

```
niri-shot                    Abrir el overlay interactivo
niri-shot --output NOMBRE    Capturar ese output (por defecto el enfocado)
niri-shot --output-dir DIR   Directorio de salida
niri-shot --no-copy          No copiar al portapapeles
niri-shot --no-notify        No notificar
niri-shot --capture-test F   Capturar el output completo a F y salir
niri-shot --smoke-test       Overlay de prueba, dibuja y sale solo
niri-shot --verbose          Logs de depuración
```

En `--smoke-test` el overlay se abre 2 segundos, fija una selección de ejemplo,
dibuja rectángulo/línea/flecha, prueba deshacer/rehacer y guarda el PNG en
`--output-dir` (o en el directorio por defecto). Es útil para comprobar la
integración con el compositor sin tocar el teclado.

## Cómo está hecho

- `src/main.c`: conexión Wayland, registry, outputs, asiento, puntero/teclado,
  superficie layer-shell, lógica de selección/arrastre y bucle de eventos.
- `src/capture.c`: captura del output con `zwlr_screencopy_manager_v1`.
- `src/render.c`: dibujo con Cairo (fondo congelado, atenuado, selección,
  anotaciones, barra de herramientas, pistas).
- `src/shapes.c`: modelo de formas, historial de deshacer/rehacer y pintado.
- `src/save.c`: recorte a resolución nativa, PNG, portapapeles y notificación.
- `src/shm.c`: buffers compartidos (`wl_shm`).
- `protocols/`: XML vendorizados de `wlr-layer-shell`, `wlr-screencopy` y
  `xdg-shell` (este último solo porque layer-shell referencia `xdg_popup`).

La captura se congela antes de mapear el overlay. El overlay se ancla a los
cuatro bordes del output con `exclusive-zone = -1` y `keyboard-interactivity =
exclusive`, por lo que recibe ratón y teclado también desde el overview.

## Limitaciones

- Se captura **un output** por invocación: el enfocado (o `--output`).
- La escala fraccionaria se dibuja con `buffer-scale` entero de Wayland; en
  escalas fraccionarias (p. ej. 1.25) puede verse algo suavizada, aunque la
  captura guardada conserva la resolución nativa del output.
- El portapapeles depende de `wl-copy` (`wl-clipboard`).
- El texto es de una sola línea y se edita al vuelo antes de confirmarlo: no
  hay cursor móvil ni pegado desde el portapapeles.
- No incluye repetidor de teclas propio: mantener una flecha pulsada no repite
  el movimiento (Niri tampoco envía repeticiones a los clientes Wayland).

## Estado / pruebas

Probado en Niri 26.04 (Wayland, output 1366×768 escala 1):

- captura completa y por área,
- mover y redimensionar la selección,
- rectángulo, línea y flecha, cambio de color,
- deshacer/rehacer, borrado,
- guardado y copia al portapapeles,
- lanzado desde el overview, con ratón y teclado reales.
