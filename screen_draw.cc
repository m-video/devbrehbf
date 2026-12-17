#include "screen_draw.h"

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <lvgl.h>

#include <cstdlib>
#include <cstring>
#include <string>

#include "board.h"
#include "cjson_utils.h"
#include "display.h"

#define TAG "ScreenDraw"

namespace {

constexpr size_t kMaxCommands = 64;

// The drawing layer is an ARGB canvas on LVGL's top layer, so it sits above
// the chat UI. Everything below runs under DisplayLockGuard (LVGL lock).
lv_obj_t* g_canvas = nullptr;
void* g_canvas_buffer = nullptr;

bool EnsureCanvas() {
    if (g_canvas != nullptr) {
        return true;
    }
    lv_display_t* disp = lv_display_get_default();
    if (disp == nullptr) {
        return false;
    }
    int32_t width = lv_display_get_horizontal_resolution(disp);
    int32_t height = lv_display_get_vertical_resolution(disp);
    size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;  // ARGB8888

    g_canvas_buffer = heap_caps_calloc(1, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (g_canvas_buffer == nullptr) {
        g_canvas_buffer = heap_caps_calloc(1, bytes, MALLOC_CAP_8BIT);
    }
    if (g_canvas_buffer == nullptr) {
        ESP_LOGE(TAG, "Not enough memory for the %u byte drawing buffer", static_cast<unsigned>(bytes));
        return false;
    }

    g_canvas = lv_canvas_create(lv_layer_top());
    lv_canvas_set_buffer(g_canvas, g_canvas_buffer, width, height, LV_COLOR_FORMAT_ARGB8888);
    lv_obj_set_pos(g_canvas, 0, 0);
    lv_obj_remove_flag(g_canvas, LV_OBJ_FLAG_CLICKABLE);  // let touches reach the UI below
    lv_canvas_fill_bg(g_canvas, lv_color_black(), LV_OPA_TRANSP);
    return true;
}

lv_color_t ParseColor(const char* name) {
    struct NamedColor {
        const char* name;
        uint32_t rgb;
    };
    static const NamedColor kNamed[] = {
        {"white", 0xFFFFFF}, {"black", 0x000000}, {"red", 0xFF0000},   {"green", 0x00FF00},
        {"blue", 0x0000FF},  {"yellow", 0xFFFF00}, {"cyan", 0x00FFFF}, {"magenta", 0xFF00FF},
        {"orange", 0xFF8000}, {"gray", 0x808080},
    };
    if (name == nullptr) {
        return lv_color_white();
    }
    if (name[0] == '#' && std::strlen(name) == 7) {
        return lv_color_hex(static_cast<uint32_t>(std::strtoul(name + 1, nullptr, 16)));
    }
    for (const auto& color : kNamed) {
        if (std::strcmp(name, color.name) == 0) {
            return lv_color_hex(color.rgb);
        }
    }
    return lv_color_white();
}

int GetInt(const cJSON* obj, const char* key, int fallback) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(item) ? item->valueint : fallback;
}

const char* GetString(const cJSON* obj, const char* key) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsString(item) ? item->valuestring : nullptr;
}

bool GetBool(const cJSON* obj, const char* key, bool fallback) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsBool(item) ? cJSON_IsTrue(item) : fallback;
}

void DrawCommand(lv_layer_t* layer, const cJSON* cmd) {
    const char* type = GetString(cmd, "type");
    if (type == nullptr) {
        return;
    }
    lv_color_t color = ParseColor(GetString(cmd, "color"));
    bool fill = GetBool(cmd, "fill", true);
    int line_width = GetInt(cmd, "width", 2);
    int x = GetInt(cmd, "x", 0);
    int y = GetInt(cmd, "y", 0);

    if (std::strcmp(type, "pixel") == 0) {
        lv_draw_rect_dsc_t dsc;
        lv_draw_rect_dsc_init(&dsc);
        dsc.bg_color = color;
        dsc.bg_opa = LV_OPA_COVER;
        dsc.border_width = 0;
        lv_area_t area = {x, y, x, y};
        lv_draw_rect(layer, &dsc, &area);

    } else if (std::strcmp(type, "rect") == 0 || std::strcmp(type, "circle") == 0) {
        bool circle = std::strcmp(type, "circle") == 0;
        lv_area_t area;
        if (circle) {
            // For circles, x and y are the center and "r" is the radius.
            int r = GetInt(cmd, "r", 10);
            if (r <= 0) return;
            area = {x - r, y - r, x + r - 1, y + r - 1};
        } else {
            int w = GetInt(cmd, "w", 10);
            int h = GetInt(cmd, "h", 10);
            if (w <= 0 || h <= 0) return;
            area = {x, y, x + w - 1, y + h - 1};
        }

        lv_draw_rect_dsc_t dsc;
        lv_draw_rect_dsc_init(&dsc);
        dsc.radius = circle ? LV_RADIUS_CIRCLE : GetInt(cmd, "radius", 0);
        if (fill) {
            dsc.bg_color = color;
            dsc.bg_opa = LV_OPA_COVER;
            dsc.border_width = 0;
        } else {
            dsc.bg_opa = LV_OPA_TRANSP;
            dsc.border_color = color;
            dsc.border_opa = LV_OPA_COVER;
            dsc.border_width = line_width;
        }
        lv_draw_rect(layer, &dsc, &area);

    } else if (std::strcmp(type, "line") == 0) {
        lv_draw_line_dsc_t dsc;
        lv_draw_line_dsc_init(&dsc);
        dsc.color = color;
        dsc.width = line_width;
        dsc.p1.x = x;
        dsc.p1.y = y;
        dsc.p2.x = GetInt(cmd, "x2", x);
        dsc.p2.y = GetInt(cmd, "y2", y);
        lv_draw_line(layer, &dsc);

    } else if (std::strcmp(type, "text") == 0) {
        const char* text = GetString(cmd, "text");
        if (text == nullptr) {
            return;
        }
        lv_draw_label_dsc_t dsc;
        lv_draw_label_dsc_init(&dsc);
        dsc.color = color;
        dsc.text = text;
        dsc.font = lv_font_default();
        int32_t right = lv_display_get_horizontal_resolution(lv_display_get_default()) - 1;
        lv_area_t area = {x, y, right, y + 40};
        lv_draw_label(layer, &dsc, &area);
    }
}

ToolResult DrawCommands(const std::string& json) {
    CJsonUniquePtr commands(cJSON_Parse(json.c_str()));
    if (!commands || !cJSON_IsArray(commands.get())) {
        return std::unexpected(std::string("'commands' must be a JSON array of shape objects"));
    }
    int count = cJSON_GetArraySize(commands.get());
    if (count > static_cast<int>(kMaxCommands)) {
        return std::unexpected("Too many commands (max " + std::to_string(kMaxCommands) + ")");
    }

    DisplayLockGuard lock(Board::GetInstance().GetDisplay());
    if (!EnsureCanvas()) {
        return std::unexpected(std::string("Could not allocate the drawing layer"));
    }
    lv_layer_t layer;
    lv_canvas_init_layer(g_canvas, &layer);
    cJSON* cmd = nullptr;
    cJSON_ArrayForEach(cmd, commands.get()) {
        DrawCommand(&layer, cmd);
    }
    lv_canvas_finish_layer(g_canvas, &layer);
    lv_obj_remove_flag(g_canvas, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(g_canvas);
    return std::string("Drew " + std::to_string(count) + " shape(s) on the 240x240 screen");
}

ToolResult ClearCanvas() {
    DisplayLockGuard lock(Board::GetInstance().GetDisplay());
    if (g_canvas == nullptr) {
        return std::string("The drawing layer is already empty");
    }
    lv_canvas_fill_bg(g_canvas, lv_color_black(), LV_OPA_TRANSP);
    lv_obj_invalidate(g_canvas);
    return std::string("Drawing cleared");
}

ToolResult SetCanvasVisible(bool visible) {
    DisplayLockGuard lock(Board::GetInstance().GetDisplay());
    if (visible) {
        if (!EnsureCanvas()) {
            return std::unexpected(std::string("Could not allocate the drawing layer"));
        }
        lv_obj_remove_flag(g_canvas, LV_OBJ_FLAG_HIDDEN);
    } else if (g_canvas != nullptr) {
        lv_obj_add_flag(g_canvas, LV_OBJ_FLAG_HIDDEN);
    }
    return std::string(visible ? "Drawing layer shown" : "Drawing layer hidden");
}

}  // namespace

void RegisterScreenDrawTools(McpServer& server) {
    server.AddTool("self.screen.draw",
        "Draw shapes on the 240x240 screen, over whatever is shown. 'commands' is a JSON array string, e.g. "
        "[{\"type\":\"rect\",\"x\":10,\"y\":10,\"w\":100,\"h\":50,\"color\":\"red\"},"
        "{\"type\":\"text\",\"x\":12,\"y\":70,\"text\":\"Hola\",\"color\":\"white\"}]. "
        "Types: pixel(x,y); line(x,y,x2,y2,width); rect(x,y,w,h,radius); circle(x,y,r) where x,y is the center; "
        "text(x,y,text). Common fields: color (name or #RRGGBB), fill (bool, default true), width (outline/line width). "
        "Coordinates go from 0 to 239. The drawing layer is shown automatically.",
        PropertyList({Property("commands", kPropertyTypeString)}),
        [](const PropertyList& properties) {
            return DrawCommands(properties["commands"].value<std::string>());
        });

    server.AddTool("self.screen.clear",
        "Erase everything drawn with self.screen.draw.",
        PropertyList(),
        [](const PropertyList&) { return ClearCanvas(); });

    server.AddTool("self.screen.set_visible",
        "Show or hide the drawing layer without erasing it.",
        PropertyList({Property("visible", kPropertyTypeBoolean)}),
        [](const PropertyList& properties) {
            return SetCanvasVisible(properties["visible"].value<bool>());
        });
}
