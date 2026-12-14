#pragma once

#include <curl/curl.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace absmartly::detail {

inline std::string build_url_with_query(const std::string& url,
                                        const std::map<std::string, std::string>& query) {
    if (query.empty()) return url;
    std::ostringstream oss;
    oss << url;
    bool has_query = url.find('?') != std::string::npos;
    CURL* curl = curl_easy_init();
    if (curl) {
        for (const auto& [key, value] : query) {
            oss << (has_query ? '&' : '?');
            has_query = true;
            char* encoded_key = curl_easy_escape(curl, key.c_str(), static_cast<int>(key.size()));
            char* encoded_value = curl_easy_escape(curl, value.c_str(), static_cast<int>(value.size()));
            if (!encoded_key || !encoded_value) {
                curl_free(encoded_key);
                curl_free(encoded_value);
                curl_easy_cleanup(curl);
                throw std::runtime_error("Failed to URL-encode query parameter");
            }
            oss << encoded_key << '=' << encoded_value;
            curl_free(encoded_key);
            curl_free(encoded_value);
        }
        curl_easy_cleanup(curl);
    }
    return oss.str();
}

inline curl_slist* build_header_list(const std::map<std::string, std::string>& headers) {
    curl_slist* list = nullptr;
    for (const auto& [key, value] : headers) {
        std::string header = key + ": " + value;
        list = curl_slist_append(list, header.c_str());
    }
    return list;
}

inline bool has_header(const std::map<std::string, std::string>& headers, const char* name) {
    for (const auto& [key, value] : headers) {
        if (key.size() == std::strlen(name) &&
            std::equal(key.begin(), key.end(), name, [](char a, char b) {
                // ASCII folding: std::tolower follows the process locale (Turkish 'I').
                return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b;
            })) {
            return true;
        }
    }
    return false;
}

// Advertises in Accept-Encoding, and transparently decodes, every content coding
// this libcurl was built with (gzip and deflate with zlib, br with brotli, zstd
// with zstd). A response without Content-Encoding is passed through unchanged.
// A caller that sends its own Accept-Encoding or a Range gets the encoded bytes
// as before: a byte range of an encoded body cannot be decoded on its own.
inline void accept_compressed_response(CURL* curl, const std::map<std::string, std::string>& headers) {
    if (has_header(headers, "accept-encoding") || has_header(headers, "range")) {
        return;
    }
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
}

inline size_t write_callback(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* body = static_cast<std::vector<uint8_t>*>(userdata);
    size_t total_size = size * nmemb;
    body->insert(body->end(), reinterpret_cast<uint8_t*>(ptr),
                 reinterpret_cast<uint8_t*>(ptr) + total_size);
    return total_size;
}

} // namespace absmartly::detail
