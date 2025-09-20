#define _POSIX_C_SOURCE 200809L
#include "../include/common.h"
#include <string.h>
#include <errno.h>
#include <string.h>

static int get_mq(void) {
    key_t key = ftok(MQ_PATH, MQ_PROJ_ID);
    if (key == -1) {
        fprintf(stderr, "[client_limit] ftok fallita: %s\n", strerror(errno));
        return -1;
    }

    int mqid = msgget(key, 0666);
    if (mqid == -1) {
        fprintf(stderr, "[client_limit] msgget fallita (server non avviato?): %s\n",
                strerror(errno));
        return -1;
    }

    return mqid;
}


int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "Uso: %s <nuovo_limite_processi>\n", argv[0]);
        return 1;
    }

    int new_limit = atoi(argv[1]);
    if (new_limit <= 0) {
        fprintf(stderr, "[client_limit] valore non valido: %s (deve essere > 0)\n", argv[1]);
        return 1;
    }

    int mqid = get_mq();
    if (mqid == -1) {
        fprintf(stderr, "[client_limit] impossibile connettersi al server (coda non trovata)\n");
        return 1;
    }

    request_msg_t req;
    memset(&req, 0, sizeof(req));
    req.mtype = 1;
    req.pid   = getpid();
    req.op    = OP_SETMAX;
    req.size  = (size_t)new_limit; 
    if (msgsnd(mqid, &req, sizeof(req) - sizeof(long), 0) == -1) {
        fprintf(stderr, "[client_limit] msgsnd(SETMAX) fallita: %s\n", strerror(errno));
        return 1;
    }

    response_msg_t resp;
    if (msgrcv(mqid, &resp, sizeof(resp) - sizeof(long), req.pid, 0) < 0) {
        fprintf(stderr, "[client_limit] msgrcv(SETMAX) fallita: %s\n", strerror(errno));
        return 1;
    }

    if (resp.status != 0) {
        fprintf(stderr, "[client_limit] errore server: %s\n",
                resp.err[0] ? resp.err : "errore non specificato");
        return 1;
    }

    printf("[client_limit] nuovo limite impostato: %s\n", resp.hash_hex);
    return 0;
}
