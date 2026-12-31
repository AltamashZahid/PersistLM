#include "httplib.h"
#include <cstdio>

int main() {
    httplib::Server server;

    server.Get("/", [](const httplib::Request&, httplib::Response& res) {
        res.set_content("hello", "text/plain");
    });

    printf("open http://localhost:8080\n");
    fflush(stdout);
    if (!server.listen("127.0.0.1", 8080)) {
        fprintf(stderr, "error: cannot use port 8080\n");
        return 1;
    }
}