#include <signal.h>
#include <stdio.h>
#include <string.h>

#include "src/config.h"
#include "src/log.h"
#include "src/migrate.h"
#include "src/people/handler.h"
#include "src/server.h"

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);

    if (argc > 2 || (argc == 2 && strcmp(argv[1], "--migrate") != 0)) {
        fprintf(stderr, "usage: %s [--migrate]\n", argc > 0 ? argv[0] : "rinha_server");
        return 1;
    }

    app_config_t cfg = {};
    if (!config_load(&cfg)) {
        fprintf(stderr, "failed to load configuration\n");
        return 1;
    }
    log_init(cfg.log_level, cfg.log_format);

    if (argc == 2) {
        return migrate_run(&cfg);
    }

    people_handler_t *people = people_handler_create();
    if (people == nullptr) {
        log_event(LOG_LEVEL_ERROR, "main", "failed to initialize people handler");
        return 1;
    }

    http_handler_t router = people_handler_as_http_handler(people);
    server_t *srv = server_create(&cfg, &router);
    if (srv == nullptr) {
        log_event(LOG_LEVEL_ERROR, "main", "failed to initialize server");
        people_handler_destroy(people);
        return 1;
    }

    int rc = server_run(srv);
    server_destroy(srv);
    people_handler_destroy(people);
    return rc;
}
