#ifndef VLIV_PORTABLE_HTTP_HPP
#define VLIV_PORTABLE_HTTP_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

bool is_http_url(const std::string& path);
std::vector<uint8_t> download_http(const std::string& url, size_t limit,
                                   std::string *effective = nullptr);

#endif
