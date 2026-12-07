# Reglas de trabajo

## Instalar siempre la versión nueva

Cada vez que se actualice el proyecto (cambio de código y compilación):

1. Compilar con `make`.
2. Ejecutar `make install` para que `~/.local/bin/niri-shot` quede actualizado.
3. Verificar que el binario instalado es el nuevo, por ejemplo:

   ```sh
   md5sum niri-shot ~/.local/bin/niri-shot
   ```

   Los dos hashes deben coincidir.

No dejar copias antiguas del binario: el atajo de Niri (`Mod+Shift+S`) lanza
`niri-shot` desde el `PATH`, así que si la copia instalada no se actualiza, el
atajo sigue abriendo la versión vieja aunque el proyecto compile bien.
