#ifndef CORAL_INCLUDE_CORAL_NET_WIN7_HTTPS_H_INCLUDED
#define CORAL_INCLUDE_CORAL_NET_WIN7_HTTPS_H_INCLUDED

#include <curl/curl.h>

namespace coral::net::win7 {
// 只设置当前请求。保留 Schannel 的系统信任链、主机名和吊销检查。
inline bool configure_https(CURL* easy)
{
    return easy &&
        curl_easy_setopt(easy, CURLOPT_SSLVERSION, static_cast<long>(CURL_SSLVERSION_TLSv1_2)) == CURLE_OK &&
        curl_easy_setopt(easy, CURLOPT_PROTOCOLS_STR, "https") == CURLE_OK &&
        curl_easy_setopt(easy, CURLOPT_REDIR_PROTOCOLS_STR, "https") == CURLE_OK &&
        curl_easy_setopt(easy, CURLOPT_SSL_VERIFYPEER, 1L) == CURLE_OK &&
        curl_easy_setopt(easy, CURLOPT_SSL_VERIFYHOST, 2L) == CURLE_OK;
}

inline bool secure_connection_failed(CURLcode error)
{
    return error == CURLE_PEER_FAILED_VERIFICATION || error == CURLE_SSL_CONNECT_ERROR ||
        error == CURLE_SSL_CERTPROBLEM || error == CURLE_SSL_CACERT_BADFILE ||
        error == CURLE_SSL_CIPHER || error == CURLE_SSL_ISSUER_ERROR;
}
} // 命名空间 coral::net::win7 结束

#endif
