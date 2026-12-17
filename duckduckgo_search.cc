#include "duckduckgo_search.h"

#include <esp_log.h>

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

#include "board.h"
#include "web_search_format.h"

#define TAG "DuckDuckGo"

namespace {

constexpr char kToolName[] = "self.duckduckgo.web_search";
constexpr char kSearchUrl[] = "https://html.duckduckgo.com/html/?q=";
// The HTML results page is large; the first results are near the top, so a
// capped read still yields results. Needs PSRAM on boards with little RAM.
constexpr size_t kMaxBodyBytes = 96 * 1024;
constexpr size_t kMaxResults = 5;
constexpr size_t kMaxSnippetBytes = 300;
constexpr char kBrowserUserAgent[] =
    "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/120.0 Safari/537.36";

struct SearchHit {
    std::string title;
    std::string url;
    std::string snippet;
};

void ReplaceAll(std::string& text, const std::string& from, const std::string& to) {
    size_t pos = 0;
    while ((pos = text.find(from, pos)) != std::string::npos) {
        text.replace(pos, from.size(), to);
        pos += to.size();
    }
}

int HexValue(char c) {
    unsigned char u = static_cast<unsigned char>(c);
    if (u >= '0' && u <= '9') return u - '0';
    if (u >= 'a' && u <= 'f') return u - 'a' + 10;
    if (u >= 'A' && u <= 'F') return u - 'A' + 10;
    return -1;
}

std::string UrlEncode(const std::string& text) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : text) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else if (c == ' ') {
            out += '+';
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 0x0F];
        }
    }
    return out;
}

std::string UrlDecode(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '+') {
            out += ' ';
        } else if (text[i] == '%' && i + 2 < text.size()) {
            int hi = HexValue(text[i + 1]);
            int lo = HexValue(text[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out += static_cast<char>(hi * 16 + lo);
                i += 2;
            } else {
                out += text[i];
            }
        } else {
            out += text[i];
        }
    }
    return out;
}

// Strips tags, decodes the common HTML entities and collapses whitespace.
std::string CleanText(const std::string& html) {
    std::string text;
    bool in_tag = false;
    for (char c : html) {
        if (c == '<') {
            in_tag = true;
        } else if (c == '>') {
            in_tag = false;
            text += ' ';
        } else if (!in_tag) {
            text += c;
        }
    }
    ReplaceAll(text, "&quot;", "\"");
    ReplaceAll(text, "&#x27;", "'");
    ReplaceAll(text, "&#39;", "'");
    ReplaceAll(text, "&lt;", "<");
    ReplaceAll(text, "&gt;", ">");
    ReplaceAll(text, "&nbsp;", " ");
    ReplaceAll(text, "&amp;", "&");

    std::string out;
    bool last_was_space = true;
    for (char c : text) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!last_was_space) out += ' ';
            last_was_space = true;
        } else {
            out += c;
            last_was_space = false;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// DuckDuckGo wraps targets as //duckduckgo.com/l/?uddg=<encoded url>&rut=...
std::string ResolveLink(const std::string& href) {
    std::string link = href;
    size_t uddg = link.find("uddg=");
    if (uddg != std::string::npos) {
        size_t start = uddg + 5;
        size_t end = link.find('&', start);
        link = UrlDecode(link.substr(start, end == std::string::npos ? std::string::npos : end - start));
    }
    if (link.rfind("//", 0) == 0) {
        link = "https:" + link;
    }
    if (link.rfind("http://", 0) != 0 && link.rfind("https://", 0) != 0) {
        return "";
    }
    return link;
}

std::vector<SearchHit> ParseResults(const std::string& html) {
    const std::string kTitleMarker = "class=\"result__a\"";
    const std::string kSnippetMarker = "class=\"result__snippet\"";
    std::vector<SearchHit> hits;
    size_t pos = 0;

    while (hits.size() < kMaxResults) {
        size_t marker = html.find(kTitleMarker, pos);
        if (marker == std::string::npos) break;
        size_t tag_begin = html.rfind('<', marker);
        size_t tag_end = html.find('>', marker);
        if (tag_begin == std::string::npos || tag_end == std::string::npos) break;
        size_t close = html.find("</a>", tag_end);
        if (close == std::string::npos) break;
        size_t next_marker = html.find(kTitleMarker, tag_end);

        SearchHit hit;
        std::string tag = html.substr(tag_begin, tag_end - tag_begin);
        size_t href = tag.find("href=\"");
        if (href != std::string::npos) {
            size_t value_start = href + 6;
            size_t value_end = tag.find('"', value_start);
            if (value_end != std::string::npos) {
                hit.url = ResolveLink(tag.substr(value_start, value_end - value_start));
            }
        }
        hit.title = CleanText(html.substr(tag_end + 1, close - tag_end - 1));

        size_t snippet = html.find(kSnippetMarker, close);
        if (snippet != std::string::npos && (next_marker == std::string::npos || snippet < next_marker)) {
            size_t snip_begin = html.find('>', snippet);
            size_t snip_close = std::min(html.find("</a>", snip_begin), html.find("</div>", snip_begin));
            if (snip_begin != std::string::npos && snip_close != std::string::npos && snip_close > snip_begin) {
                hit.snippet = TruncateUtf8(CleanText(html.substr(snip_begin + 1, snip_close - snip_begin - 1)),
                                           kMaxSnippetBytes);
            }
        }

        if (!hit.url.empty() && !hit.title.empty()) {
            hits.push_back(hit);
        }
        pos = close + 4;
    }
    return hits;
}

template <typename HttpT>
std::string ReadBodyUpTo(HttpT& http, size_t max_bytes) {
    std::string body;
    char buffer[1024];
    while (body.size() < max_bytes) {
        auto read = http.Read(buffer, sizeof(buffer));
        if (!read || *read <= 0) break;
        size_t n = std::min(static_cast<size_t>(*read), max_bytes - body.size());
        body.append(buffer, n);
    }
    return body;
}

std::string FormatHits(const std::vector<SearchHit>& hits, const std::string& query) {
    std::string out = "DuckDuckGo results for \"" + query + "\":\n";
    for (size_t i = 0; i < hits.size(); ++i) {
        out += std::to_string(i + 1) + ". " + hits[i].title + "\n   " + hits[i].url + "\n";
        if (!hits[i].snippet.empty()) {
            out += "   " + hits[i].snippet + "\n";
        }
    }
    return out;
}

ToolResult Search(const PropertyList& properties) {
    std::string query = properties["query"].value<std::string>();
    if (query.find_first_not_of(" \t\r\n") == std::string::npos) {
        return std::unexpected(std::string("Enter a search query"));
    }

    auto network = Board::GetInstance().GetNetwork();
    auto http = network ? network->CreateHttp(3) : nullptr;
    if (!http) {
        return std::unexpected(std::string("Network unavailable"));
    }
    http->SetTimeout(10000);
    http->SetHeader("User-Agent", kBrowserUserAgent);
    http->SetHeader("Accept", "text/html");
    if (auto opened = http->Open("GET", std::string(kSearchUrl) + UrlEncode(query)); !opened) {
        return std::unexpected("Could not connect to DuckDuckGo: " + opened.error().ToString());
    }
    auto status = http->GetStatusCode();
    if (!status) {
        return std::unexpected("Could not read DuckDuckGo status: " + status.error().ToString());
    }
    if (*status != 200) {
        return std::unexpected("DuckDuckGo returned HTTP " + std::to_string(*status));
    }
    std::string body = ReadBodyUpTo(*http, kMaxBodyBytes);
    http->Close();

    auto hits = ParseResults(body);
    if (hits.empty()) {
        if (body.find("anomaly") != std::string::npos) {
            return std::unexpected(std::string("DuckDuckGo blocked the request (rate limit); try again later"));
        }
        return std::string("No results found for \"" + query + "\"");
    }
    ESP_LOGI(TAG, "Found %d results", static_cast<int>(hits.size()));
    return FormatHits(hits, query);
}

}  // namespace

void RegisterDuckDuckGoSearchTool(McpServer& server) {
    server.AddTool(kToolName,
        "Search the web with DuckDuckGo. Returns the top results with title, URL and a short snippet. "
        "Use it for current events or facts you do not know.",
        PropertyList({Property("query", kPropertyTypeString)}),
        [](const PropertyList& properties) { return Search(properties); });
}
