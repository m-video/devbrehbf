# Waveshare ESP32-S3-Touch-LCD-1.54 — firmware con búsqueda DuckDuckGo y dibujo 240x240

Esta carpeta es la placa `waveshare/esp32-s3-touch-lcd-1.54` extraída de xiaozhi-esp32 (v2.6.0),
con dos herramientas MCP añadidas:

| Herramienta | Archivo | Qué hace |
|---|---|---|
| `self.duckduckgo.web_search` | `duckduckgo_search.cc` | Busca en DuckDuckGo (HTML) y devuelve hasta 5 resultados con título, URL y resumen. |
| `self.screen.draw` | `screen_draw.cc` | Dibuja formas sobre la pantalla 240x240 (pixel, línea, rectángulo, círculo, texto). |
| `self.screen.clear` | `screen_draw.cc` | Borra lo dibujado. |
| `self.screen.set_visible` | `screen_draw.cc` | Muestra u oculta la capa de dibujo. |

Cambio en `esp32-s3-touch-lcd-1.54.cc`: se incluyen los dos encabezados y se registran las herramientas
dentro de `InitializeTools()`. Los `.cc` de la carpeta se compilan solos (CMake usa `boards/<placa>/*.cc`).

## Compilar

1. Usa el proyecto completo xiaozhi-esp32 (esta carpeta sola no compila: depende de `main/`, `Kconfig` y `CMakeLists.txt`).
   Reemplaza la carpeta de la placa:
   ```bash
   cp -r esp32-s3-touch-lcd-1.54 xiaozhi-esp32-main/main/boards/waveshare/
   ```
2. Instala ESP-IDF (la versión que indica el README del proyecto) y activa el entorno.
3. Compila con el script del proyecto:
   ```bash
   cd xiaozhi-esp32-main
   python scripts/build.py waveshare/esp32-s3-touch-lcd-1.54
   ```
   Alternativa manual:
   ```bash
   idf.py set-target esp32s3
   idf.py menuconfig      # Xiaozhi Assistant -> Board Type -> Waveshare ESP32-S3-Touch-LCD-1.54
   idf.py build
   idf.py merge-bin
   ```
4. El binario completo (bootloader + tabla de particiones + app) queda en `build/merged-binary.bin`.
   Grábalo en el offset `0x0`:
   ```bash
   esptool.py --chip esp32s3 write_flash 0x0 build/merged-binary.bin
   ```
   O usa `idf.py flash`.

## Notas

- La búsqueda necesita WiFi conectado. DuckDuckGo no tiene API pública para esto: se lee su página HTML,
  así que puede limitar peticiones (HTTP 202 / "anomaly") o cambiar su estructura. En ese caso la herramienta
  devuelve un error claro.
- La lectura de la página usa hasta 96 KB de RAM. En placas con PSRAM no hay problema; el buffer de dibujo
  (240x240 ARGB8888, ~225 KB) también prefiere PSRAM.
- El texto usa la fuente por defecto de LVGL; no soporta tamaños distintos ni caracteres chinos.
- Para dibujar, la IA envía un JSON de formas en el parámetro `commands`, por ejemplo:
  `[{"type":"rect","x":10,"y":10,"w":100,"h":50,"color":"red"},{"type":"text","x":12,"y":70,"text":"Hola","color":"white"}]`
- **Estado de verificación:** el código se escribió contra las APIs que ya usa el proyecto (MCP, LVGL 9,
  `DisplayLockGuard`, `Http`), pero no se pudo compilar en este entorno porque no tiene ESP-IDF ni acceso a red.
  Si el build muestra errores, lo más probable son detalles de versión de LVGL en `screen_draw.cc`.
