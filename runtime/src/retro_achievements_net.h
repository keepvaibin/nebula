// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The one request RetroAchievements takes, a POST over HTTPS, with certificates always checked and no redirect followed:
// WinHTTP on Windows, NSURLSession on Apple's systems, the game's own BoringSSL with Mozilla's roots elsewhere (as mods'
// requests in luma_net.cpp). Blocks; a thread of the caller's own.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace galaxy::retro {

inline constexpr std::string_view kSite = "https://retroachievements.org/";
inline constexpr std::size_t kAnswerMost = 8u << 20;

// The HTTP status with the answer's body in `answer`; 0 with no answer, and for any address that is not on kSite.
int https_post(const std::string& url, const std::string& body, const std::string& content_type,
               const std::string& user_agent, std::string& answer);

// The BoringSSL client by itself, for its test: `name`:`port`, roots as PEM.
int tls_post(const std::string& name, unsigned short port, const std::string& path, const std::string& body,
             const std::string& content_type, const std::string& user_agent, std::string_view roots, std::string& answer);

}  // namespace galaxy::retro
