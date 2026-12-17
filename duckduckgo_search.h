#ifndef DUCKDUCKGO_SEARCH_H_
#define DUCKDUCKGO_SEARCH_H_

#include "mcp_server.h"

// Registers "self.duckduckgo.web_search", a web search backed by DuckDuckGo's HTML endpoint.
void RegisterDuckDuckGoSearchTool(McpServer& server);

#endif  // DUCKDUCKGO_SEARCH_H_
