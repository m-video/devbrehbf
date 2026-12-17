#ifndef SCREEN_DRAW_H_
#define SCREEN_DRAW_H_

#include "mcp_server.h"

// Registers the drawing tools for the 240x240 screen:
//   self.screen.draw, self.screen.clear, self.screen.set_visible
void RegisterScreenDrawTools(McpServer& server);

#endif  // SCREEN_DRAW_H_
