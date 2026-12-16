#include <signal.h>
#include <stdio.h>

#include "src/config.h"
#include "src/people/handler.h"
#include "src/server.h"

int main(void) {
    signal(SIGPIPE, SIG_IGN);

    app_config_t cfg = {};
    if (!config_load(&cfg)) {
        fprintf(stderr, "failed to load configuration\n");
        return 1;
    }

    people_handler_t *people = people_handler_create();
    if (people == nullptr) {
        fprintf(stderr, "failed to initialize people handler\n");
        return 1;
    }

    http_handler_t router = people_handler_as_http_handler(people);
    server_t *srv = server_create(&cfg, &router);
    if (srv == nullptr) {
        fprintf(stderr, "failed to initialize server\n");
        people_handler_destroy(people);
        return 1;
    }

    int rc = server_run(srv);
    server_destroy(srv);
    people_handler_destroy(people);
    return rc;
}
