#pragma once

#include <esp_http_server.h>

namespace eggo {

class EggoWebServer {
public:
    EggoWebServer() = default;
    ~EggoWebServer();

    void Start();
    void Stop();
    bool IsRunning() const { return server_ != nullptr; }

private:
    static esp_err_t HandleIndex(httpd_req_t* req);
    static esp_err_t HandleGetConfig(httpd_req_t* req);
    static esp_err_t HandlePostConfig(httpd_req_t* req);
    static esp_err_t HandleGetToys(httpd_req_t* req);
    static esp_err_t HandlePostToys(httpd_req_t* req);
    static esp_err_t HandleGetWheel(httpd_req_t* req);
    static esp_err_t HandlePostWheel(httpd_req_t* req);
    static esp_err_t HandlePostAction(httpd_req_t* req);
    static esp_err_t HandleGetScreenshot(httpd_req_t* req);

    httpd_handle_t server_ = nullptr;
    bool mdns_started_ = false;
};

}  // namespace eggo
