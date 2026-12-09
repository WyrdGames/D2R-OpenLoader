# services/net

Network (6) and Http (16) service providers. Network holds the plugin channel wire state machine and sends through `NetworkGame`. Http validates requests and runs them on worker threads through `HttpTransport`; `http_winhttp.cpp` is the WinHTTP transport. Tests use fakes and a local loopback server.
