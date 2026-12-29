// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "retro_achievements_net.h"

#include "galaxy/windows_api.h"
#include <winhttp.h>

namespace galaxy::retro {
namespace {

struct Handle {
    HINTERNET h = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() {
        if (h != nullptr) WinHttpCloseHandle(h);
    }
};

std::wstring wide(std::string_view text) {
    if (text.empty()) return {};
    const int units = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(units > 0 ? units : 0), L'\0');
    if (units > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), units);
    return out;
}

}  // namespace

int https_post(const std::string& url, const std::string& body, const std::string& content_type,
               const std::string& user_agent, std::string& answer) {
    answer.clear();
    if (url.rfind(kSite, 0) != 0) return 0;
    const std::wstring object = wide(std::string_view(url).substr(kSite.size() - 1u));
    Handle session, connection, request;
    session.h = WinHttpOpen(wide(user_agent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                            WINHTTP_NO_PROXY_BYPASS, 0u);
    if (session.h == nullptr) return 0;
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }
    WinHttpSetTimeouts(session.h, 10000, 10000, 10000, 15000);
    connection.h = WinHttpConnect(session.h, L"retroachievements.org", INTERNET_DEFAULT_HTTPS_PORT, 0u);
    if (connection.h == nullptr) return 0;
    request.h = WinHttpOpenRequest(connection.h, L"POST", object.c_str(), nullptr, WINHTTP_NO_REFERER,
                                   WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (request.h == nullptr) return 0;
    DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof(never));
    DWORD off = WINHTTP_DISABLE_COOKIES;
    WinHttpSetOption(request.h, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off));
    const std::wstring headers = L"Content-Type: " + wide(content_type) + L"\r\n";
    const DWORD bytes = static_cast<DWORD>(body.size());
    if (!WinHttpSendRequest(request.h, headers.c_str(), static_cast<DWORD>(headers.size()),
                            const_cast<char*>(body.data()), bytes, bytes, 0u) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        return 0;
    }
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                             &status, &size, WINHTTP_NO_HEADER_INDEX)) {
        return 0;
    }
    char buffer[16 * 1024];
    for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(request.h, buffer, sizeof(buffer), &got) || answer.size() + got > kAnswerMost) {
            answer.clear();
            return 0;
        }
        if (got == 0u) break;
        answer.append(buffer, got);
    }
    return static_cast<int>(status);
}

}  // namespace galaxy::retro
