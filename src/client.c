#define _POSIX_C_SOURCE 200809L
#include "../include/common.h"
#include "../include/sha_utils.h"
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>   
#include <string.h> 
static int mq_get_existing(void) {

    key_t key = ftok(MQ_PATH, MQ_PROJ_ID);
    if (key == -1) { 
        fprintf(stderr,"[client] errore \n"); 
        return -1; 
    }

    int mqid = msgget(key, 0666);

    if (mqid == -1) {
        fprintf(stderr,"[client] impossibile aprire la coda (server non avviato!) \n"); 
        return -1; 
    }

    return mqid;
}

static int read_file_strict(const char *path, void **buf_out, size_t *size_out) {
    *buf_out = NULL;
    *size_out = 0;

    struct stat st;
    if (stat(path, &st) == -1) {
        fprintf(stderr, "[client] impossibile aprire '%s': non esiste o non accessibile\n", path);
        return -1;
    }
    if (!S_ISREG(st.st_mode)) {
        fprintf(stderr, "[client] '%s' non è un file regolare\n", path);
        return -1;
    }

    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "[client] errore apertura file: %s\n", path);
        return -1;
    }

    if (fseek(f, 0, SEEK_END) != 0) {
        fprintf(stderr, "[client] errore fseek su '%s'\n", path);
        fclose(f);
        return -1;
    }

    long sz = ftell(f);
    if (sz < 0) {
        fprintf(stderr, "[client] errore ftell su '%s'\n", path);
        fclose(f);
        return -1;
    }
    rewind(f);

    if (sz == 0) { // file vuoto
        fclose(f);
        return 0;
    }

    void *buf = malloc((size_t)sz);
    if (!buf) {
        fprintf(stderr, "[client] memoria insufficiente per '%s'\n", path);
        fclose(f);
        return -1;
    }

    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (rd != (size_t)sz) {
        fprintf(stderr, "[client] lettura incompleta di '%s' (%zu/%ld byte)\n", path, rd, sz);
        free(buf);
        return -1;
    }

    *buf_out = buf;
    *size_out = (size_t)sz;
    return 0;
}



static int send_hash_request(int mqid, const char *path) {
    void *filebuf = NULL;
    size_t fsize = 0;

    if (read_file_strict(path, &filebuf, &fsize) < 0) {
        fprintf(stderr, "[client] lettura file fallita: '%s'\n", path);
        return 1;
    }

    size_t shm_size;
    if (fsize == 0) {
        shm_size = 1;  
    } else {
        shm_size = fsize;
    }

    int shmid = shmget(IPC_PRIVATE, shm_size, 0600);
    if (shmid == -1) {
        fprintf(stderr, "[client] shmget fallita (%zu byte): %s\n",shm_size, strerror(errno));
        if (filebuf) free(filebuf);
        return 1;
    }

    void *addr = shmat(shmid, NULL, 0);
    if (addr == (void*)-1) {
        fprintf(stderr, "[client] shmat fallita: %s\n", strerror(errno));
        (void)shmctl(shmid, IPC_RMID, NULL);
        if (filebuf) free(filebuf);
        return 1;
    }

    if (fsize > 0 && filebuf) {
        memcpy(addr, filebuf, fsize);
    }

    request_msg_t req;
    memset(&req, 0, sizeof(req));
    req.mtype = 1;
    req.pid   = getpid();
    req.shmid = shmid;
    req.size  = fsize;
    req.op    = OP_HASH;

    if (msgsnd(mqid, &req, sizeof(req) - sizeof(long), 0) == -1) {
        fprintf(stderr, "[client] msgsnd(HASH) fallita: %s\n", strerror(errno));
        (void)shmdt(addr);
        (void)shmctl(shmid, IPC_RMID, NULL);
        if (filebuf) free(filebuf);
        return 1;
    }

    response_msg_t resp;
    if (msgrcv(mqid, &resp, sizeof(resp) - sizeof(long), req.pid, 0) < 0) {
        fprintf(stderr, "[client] msgrcv(HASH) fallita: %s\n", strerror(errno));
        (void)shmdt(addr);
        (void)shmctl(shmid, IPC_RMID, NULL);
        if (filebuf) free(filebuf);
        return 1;
    }

    if (shmdt(addr) == -1) {
        fprintf(stderr, "[client] shmdt: %s (continuo)\n", strerror(errno));
    }
    (void)shmctl(shmid, IPC_RMID, NULL);

    if (resp.status != 0) {
        if (resp.err[0]) {
            fprintf(stderr, "[client] errore dal server per '%s': %s\n", path, resp.err);
        } else {
            fprintf(stderr, "[client] errore dal server per '%s' (nessun dettaglio disponibile)\n", path);
        }
        if (filebuf) free(filebuf);
        return 2;
    }

    printf("%s  %s\n", resp.hash_hex, path);
    if (filebuf) free(filebuf);
    return 0;
}
#include <errno.h>
#include <string.h>

static int interactive_mode(int mqid) {
    fprintf(stderr,
        "+---------------------------------------+\n"
        "|            Client attivo              |\n"
        "+---------------------------------------+\n"
        "| - Inserisci un percorso di file e     |\n"
        "|   premi Invio per calcolare l'hash    |\n"
        "| - Digita 'X' e premi Invio per        |\n"
        "|   spegnere server e client            |\n"
        "+---------------------------------------+\n\n");

    char line[4096];

    while (1) {
        fprintf(stderr, "> ");

        char *res = fgets(line, sizeof(line), stdin);
        if (res == NULL) {
            fprintf(stderr, "[client] input terminato (EOF/errore). Uscita.\n");
            break;
        }

        size_t pos = strcspn(line, "\r\n");
        line[pos] = '\0';

        if (strcmp(line, "X") == 0) {
            request_msg_t req = {0};
            req.mtype = 1;
            req.pid   = getpid();
            req.op    = OP_SHUTDOWN;

            if (msgsnd(mqid, &req, sizeof(req) - sizeof(long), 0) == -1) {
                fprintf(stderr, "[client] msgsnd(SHUTDOWN) fallita: %s\n", strerror(errno));
                return 1;
            }

            response_msg_t resp;
            if (msgrcv(mqid, &resp, sizeof(resp) - sizeof(long), req.pid, 0) < 0) {
                fprintf(stderr, "[client] msgrcv(SHUTDOWN) fallita: %s\n", strerror(errno));
                return 1;
            }

            fprintf(stderr, "[client] server ha confermato lo shutdown.\n");
            break;
        }

        if (line[0] == '\0') {
            fprintf(stderr, "[client] percorso vuoto. Inserisci un file o 'X' per uscire.\n");
            continue;
        }

        (void)send_hash_request(mqid, line);
        
    }

    return 0;
}


int main(int argc, char **argv) {
    int mqid = mq_get_existing();
    if (mqid == -1) {
        fprintf(stderr, "Errore: avvia prima il server (./bin/server)\n");
        return 1;
    }

    if (argc > 1 && strcmp(argv[1], "-") != 0) {
        int rc = 0;
        for (int i = 1; i < argc; ++i) {
            int one = send_hash_request(mqid, argv[i]);
            if (one != 0) {
                
                if (rc == 0) {
                    rc = one;
                }
            }
        }
        return rc;
    }

    if (argc == 2 && strcmp(argv[1], "-") == 0) {
        char path[4096];
        int rc = 0;
        while (fgets(path, sizeof(path), stdin)) {
            size_t pos = strcspn(path, "\r\n");
            path[pos] = '\0';
            if (path[0] == '\0') {
                continue;
            }
            int result = send_hash_request(mqid, path);

            if (rc == 0 && result != 0) {
                rc = result;
            }
        }
        return rc;
    }

    return interactive_mode(mqid);
}
