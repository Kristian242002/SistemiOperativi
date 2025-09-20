#define _POSIX_C_SOURCE 200809L
#include "../include/common.h"
#include <string.h>
#include <errno.h>
#include <string.h>

static int get_mq(void) {
    key_t key = ftok(MQ_PATH, MQ_PROJ_ID);
    if (key == -1) {
        fprintf(stderr, "[client_status] ftok fallita: %s\n", strerror(errno));
        return -1;
    }

    int mqid = msgget(key, 0666);
    if (mqid == -1) {
        fprintf(stderr, "[client_status] msgget fallita (server non avviato?): %s\n", strerror(errno));
        return -1;
    }

    return mqid;
}

int main(void) {
    int mqid = get_mq();
    if (mqid == -1) {
        fprintf(stderr, "[client_status] impossibile connettersi al server (coda non trovata)\n");
        return 1;
    }

    request_msg_t req;
    memset(&req, 0, sizeof(req));
    req.mtype = 1;
    req.pid   = getpid();
    req.op    = OP_STATUS;

    if (msgsnd(mqid, &req, sizeof(req) - sizeof(long), 0) == -1) {
        fprintf(stderr, "[client_status] msgsnd(STATUS) fallita: %s\n", strerror(errno));
        return 1;
    }

    response_msg_t resp;
    if (msgrcv(mqid, &resp, sizeof(resp) - sizeof(long), req.pid, 0) < 0) {
        fprintf(stderr, "[client_status] msgrcv(STATUS) fallita: %s\n", strerror(errno));
        return 1;
    }

    if (resp.status != 0) {
        fprintf(stderr, "[client_status] errore dal server: %s\n",
                resp.err[0] ? resp.err : "errore non specificato");
        return 1;
    }

    printf("=== Stato server ===\n");
    printf("  %s\n", resp.err[0] ? resp.err : "(nessun dettaglio)");

    if (resp.hash_hex[0] != '\0') {
        printf("  pending_sizes: %s\n", resp.hash_hex);
    } else {
        printf("  pending_sizes: (nessuna o oltre soglia)\n");
    }

    return 0;
}
