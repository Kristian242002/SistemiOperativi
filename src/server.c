#define _POSIX_C_SOURCE 200809L

#include "../include/common.h"
#include "../include/sha_utils.h"

#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/sem.h>
#include <sys/shm.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>


static inline void LOG_ERR(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fprintf(stderr, "[server] ERROR: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
}
static inline void LOG_WARN(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fprintf(stderr, "[server] WARN : ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
}
static inline void LOG_INFO(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fprintf(stderr, "[server] INFO : ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
}

static volatile sig_atomic_t g_stop = 0;
static int g_mqid  = -1;
static int g_semid = -1; 
static volatile sig_atomic_t current_children = 0;  
static volatile sig_atomic_t max_children     = 4;  
typedef enum { 
    POLICY_SJF = 0, 
    POLICY_FCFS = 1 
} sched_policy_t;
static sched_policy_t g_policy = POLICY_SJF;

// ==================== Coda pendenti (lista singola) ====================

typedef struct pending_node {
    request_msg_t req;
    struct pending_node *next;
} pending_node_t;

static pending_node_t *q_head = NULL;
static pending_node_t *q_tail = NULL; // usata solo per FCFS

static int queue_empty(void) { return q_head == NULL; }

static void queue_insert_fcfs(const request_msg_t *r) {
    pending_node_t *node = (pending_node_t *)malloc(sizeof *node);
    if (!node) {
        fprintf(stderr, "[server] errore queue_insert_fcfs: %s\n", strerror(errno));
        return;
    }
    node->req  = *r;
    node->next = NULL;

    if (q_tail == NULL) {
        q_head = q_tail = node;
        return;
    }

    q_tail->next = node;
    q_tail       = node;
}

static void queue_insert_sjf(const request_msg_t *r) {
    pending_node_t *node = (pending_node_t *)malloc(sizeof(*node));
    if (!node) {
        fprintf(stderr, "[server] errore malloc in queue_insert_sjf: %s\n", strerror(errno));
        return;
    }
    node->req  = *r;
    node->next = NULL;
    if (q_head == NULL || r->size < q_head->req.size) {
        node->next = q_head;
        q_head = node;
        if (q_tail == NULL) {
            q_tail = node;
        }
        return;
    }
    pending_node_t *cur = q_head;
    while (cur->next && cur->next->req.size <= r->size) {
        cur = cur->next;
    }
    node->next = cur->next;
    cur->next  = node;
    if (node->next == NULL) {
        q_tail = node;
    }
}


static void queue_insert(const request_msg_t *r) {
    switch (g_policy) {
        case POLICY_FCFS:
            queue_insert_fcfs(r);
            break;

        case POLICY_SJF:
        default:
            queue_insert_sjf(r);
            break;
    }
}

static int queue_pop(request_msg_t *out) {
    if (q_head == NULL) {
        return 0;
    }

    pending_node_t *node = q_head;

    q_head = node->next;

    if (q_head == NULL) {
        q_tail = NULL;
    }

    *out = node->req;
    free(node);

    return 1;
}

static size_t queue_count(void) {
    size_t cont = 0;
    for (pending_node_t *p = q_head; p != NULL; p = p->next) {
        cont++;
    }
    return cont;
}

// Converte una dimensione in byte in formato leggibile (B, KB, MB, GB).
static void human_size(char *dst, size_t dstsz, size_t bytes) {
    const char *unit = "B";
    double value = (double)bytes;

    if (value >= 1024.0) { 
        value /= 1024.0; unit = "KB"; 
    }
    if (value >= 1024.0) { 
        value /= 1024.0; unit = "MB"; 
    }
    if (value >= 1024.0) { 
        value /= 1024.0; unit = "GB"; 
    }
    if (strcmp(unit, "B") == 0) {
        snprintf(dst, dstsz, "%.0f%s", value, unit);
    } else {
        snprintf(dst, dstsz, "%.1f%s", value, unit);
    }
}

static void queue_collect_sizes(char *buf, size_t buflen, size_t max_items) {
    if (buflen == 0) {
        return;
    }
    buf[0] = '\0';  
    size_t count = 0;
    for (pending_node_t *node = q_head; node && count < max_items; node = node->next, ++count) {
        char size_str[32];
        human_size(size_str, sizeof(size_str), node->req.size);

        size_t current_len = strlen(buf);

        size_t space_left;
        if (buflen > current_len) {
            space_left = buflen - current_len;
        } else {
            space_left = 0;
        }
        size_t space_needed = strlen(size_str);
        if (current_len > 0) {
            space_needed += 1; 
        }
        space_needed += 1;    

        if (space_needed > space_left) {
            break;
        }

        if (current_len > 0) {
            strncat(buf, ",", buflen - current_len - 1);
        }
        strncat(buf, size_str, buflen - strlen(buf) - 1);
    }
}


// ==================== Semaforo (System V) ====================

#ifndef _SEM_SEMUN_UNDEFINED
#else
union semun { int val; struct semid_ds *buf; unsigned short *array; struct seminfo *__buf; };
#endif
#define SEM_PROJ_ID 'S' 

static int sem_create_or_get(int initial_value) {
    key_t key = ftok(MQ_PATH, SEM_PROJ_ID);
    if (key == -1) {
        fprintf(stderr, "[server] errore ftok(sem): %s\n", strerror(errno));
        exit(1);
    }
    int semid = semget(key, 1, IPC_CREAT | 0666);
    if (semid == -1) {
        fprintf(stderr, "[server] errore semget: %s\n", strerror(errno));
        exit(1);
    }
    union semun arg;
    arg.val = initial_value;
    if (semctl(semid, 0, SETVAL, arg) == -1) {
        fprintf(stderr, "[server] errore semctl(SETVAL): %s\n", strerror(errno));
        exit(1);
    }

    return semid;
}

static int sem_try_take_slot(void) {
    struct sembuf op;
    op.sem_num = 0;         
    op.sem_op  = -1;     
    op.sem_flg = IPC_NOWAIT; 

    if (semop(g_semid, &op, 1) == -1) {
        if (errno == EAGAIN) {
            return 0;
        }

        fprintf(stderr, "[server] errore semop(-1): %s\n", strerror(errno));
        return 0;
    }

    return 1;
}

static void sem_release_slot(void) {
    struct sembuf op;
    op.sem_num = 0;   
    op.sem_op  = +1;  
    op.sem_flg = 0;   

    if (semop(g_semid, &op, 1) == -1) {
        fprintf(stderr, "[server] errore semop(+1): %s\n", strerror(errno));
    }
}

static void sem_recalibrate(void) {
    int desired = (int)max_children - (int)current_children;
    if (desired < 0) {
        desired = 0;
    }

    union semun arg;
    arg.val = desired;

    if (semctl(g_semid, 0, SETVAL, arg) == -1) {
        fprintf(stderr, "[server] errore semctl(SETVAL recalib): %s\n", strerror(errno));
    }
}
// ==================== Signal ====================
static void handle_sigint_term(int sig) {
    (void)sig;
    g_stop = 1;
}

static void handle_sigchld(int sig) {
    (void)sig; 

    int saved_errno = errno;  
    int reaped_count = 0;

    while (waitpid(-1, NULL, WNOHANG) > 0) {
        if (current_children > 0) {
            current_children--;
        }
        reaped_count++;
    }

    if (reaped_count > 0) {
    }

    errno = saved_errno; 
}

// ==================== MQ helpers ====================

static int mq_create_or_get(void) {
    key_t key = ftok(MQ_PATH, MQ_PROJ_ID);
    if (key == -1) {
        fprintf(stderr, "[server] errore ftok(MQ): %s\n", strerror(errno));
        exit(1);
    }
    int mqid = msgget(key, IPC_CREAT | 0666);
    if (mqid == -1) {
        fprintf(stderr, "[server] errore msgget: %s\n", strerror(errno));
        exit(1);
    }

    return mqid;
}

static ssize_t msgrcv_retry(int mqid, void *msgp, size_t msgsz, long mtype, int msgflg) {
    ssize_t result;
    while (1) {
        result = msgrcv(mqid, msgp, msgsz, mtype, msgflg);
        if (result >= 0) {
            return result;
        }
        if (errno == EINTR) {
            continue;
        }
        return -1;
    }
}

static int msgsnd_retry(int mqid, const void *msgp, size_t msgsz, int msgflg) {
    int result;

    while (1) {
        result = msgsnd(mqid, msgp, msgsz, msgflg);
        if (result == 0) {
            return 0;
        }
        if (errno == EINTR) {
            continue;
        }
        return -1;
    }
}


// ==================== Worker figlio ====================
static void process_request_child(const request_msg_t *req) {
    response_msg_t resp;
    memset(&resp, 0, sizeof(resp));
    resp.mtype = req->pid;

    void *addr = shmat(req->shmid, NULL, 0);
    if (addr == (void *)-1) {
        resp.status = errno;
        snprintf(resp.err, sizeof(resp.err), "shmat: %s", strerror(errno));
        (void)msgsnd_retry(g_mqid, &resp, sizeof(resp) - sizeof(long), 0);
        sem_release_slot();
        _exit(1);
    }

    sha256_buffer((const uint8_t *)addr, req->size, resp.hash_hex);
    resp.status = 0;

    if (shmdt(addr) == -1) {
        fprintf(stderr, "[server/child %d] shmdt fallita: %s\n", getpid(), strerror(errno));
    }

    if (shmctl(req->shmid, IPC_RMID, NULL) == -1) {
        fprintf(stderr, "[server/child %d] shmctl(IPC_RMID) fallita: %s\n", getpid(), strerror(errno));
    }


    if (msgsnd_retry(g_mqid, &resp, sizeof(resp) - sizeof(long), 0) == -1) {
        fprintf(stderr, "[server/child %d] msgsnd(resp HASH) fallita: %s\n", getpid(), strerror(errno));
    }

    fprintf(stderr, "[server/child %d] OK client_pid=%d size=%zu hash=%s\n",getpid(), (int)req->pid, req->size, resp.hash_hex);
    sem_release_slot();
    _exit(0);
}


// ==================== Dispatch ====================

static void try_dispatch_pending(void) {
    while (!queue_empty() && sem_try_take_slot()) {
        request_msg_t next;
        if (!queue_pop(&next)) { sem_release_slot(); break; }

        pid_t cpid = fork();
        if (cpid < 0) {
            queue_insert(&next);
           fprintf(stderr, "[server] errore fork (pending): %s\n", strerror(errno));
            sem_release_slot();
            break;
        }
        if (cpid == 0) {
            process_request_child(&next);
        }
        current_children++;
    }
}

static void print_usage(const char *argv0) {
    fprintf(stderr,
        "Uso: %s [--policy=sjf|fcfs]\n"
        "  -p  sjf  (default)  -> coda pendenti ordinata per dimensione crescente\n"
        "  -p fcfs            -> coda pendenti FIFO (First Come First Served)\n",
        argv0);
}

static int ieq(const char *a, const char *b) {
    while (*a != '\0' && *b != '\0') {
        char ca = tolower((unsigned char)*a);
        char cb = tolower((unsigned char)*b);

        if (ca != cb) {
            return 0; 
        }

        a++;
        b++;
    }

    return (*a == '\0' && *b == '\0');
}

static void set_policy_from(const char *val) {
    if (val == NULL || *val == '\0') {
        fprintf(stderr, "[server] errore: valore mancante per --policy\n");
        exit(1);
    }

    if (ieq(val, "sjf")) {
        g_policy = POLICY_SJF;
    } 
    else if (ieq(val, "fcfs")) {
        g_policy = POLICY_FCFS;
    } 
    else {
        fprintf(stderr, "[server] errore: valore non valido per --policy: %s\n", val);
        print_usage("server");
        exit(1);
    }
}

static void parse_args(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            print_usage(argv[0]);
            exit(0);
        }

        if (strncmp(arg, "--policy=", 10) == 0) {
            set_policy_from(arg + 10);
            continue;
        }

        if (strcmp(arg, "--policy") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "[server] errore: --policy richiede un argomento\n");
                exit(1);
            }
            set_policy_from(argv[++i]);
            continue;
        }
        if (strncmp(arg, "-p", 2) == 0) {
            if (strlen(arg) > 2) {
                set_policy_from(arg + 2);
            } else {
                if (i + 1 >= argc) {
                    fprintf(stderr, "[server] errore: -p richiede un argomento\n");
                    exit(1);
                }
                set_policy_from(argv[++i]);
            }
            continue;
        }

        fprintf(stderr, "[server] errore: argomento sconosciuto: %s\n", arg);
        print_usage(argv[0]);
        exit(1);
    }
}


// ==================== main ====================

int main(int argc, char **argv) {
    parse_args(argc, argv);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigint_term;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;

    if (sigaction(SIGINT, &sa, NULL) == -1) {
        fprintf(stderr, "[server] sigaction(SIGINT) fallita: %s\n", strerror(errno));
    }
    if (sigaction(SIGTERM, &sa, NULL) == -1) {
        fprintf(stderr, "[server] sigaction(SIGTERM) fallita: %s\n", strerror(errno));
    }

    struct sigaction sc;
    memset(&sc, 0, sizeof(sc));
    sc.sa_handler = handle_sigchld;
    sigemptyset(&sc.sa_mask);
    sc.sa_flags = SA_RESTART | SA_NOCLDSTOP;

    if (sigaction(SIGCHLD, &sc, NULL) == -1) {
        fprintf(stderr, "[server] errore sigaction(SIGCHLD): %s\n", strerror(errno));
    }

    g_mqid  = mq_create_or_get();
    g_semid = sem_create_or_get((int)max_children );

    printf("[server] online\n");
    if (g_policy == POLICY_SJF) {
        printf("         policy       = SJF\n");
    } else {
        printf("         policy       = FCFS\n");
    }
    printf("         max_children = %d\n", (int)max_children);


    while (!g_stop) {
        request_msg_t req;
        ssize_t n = msgrcv_retry(g_mqid, &req, sizeof(req) - sizeof(long), 1, 0);
        if (n < 0) {
            if (errno == EIDRM || errno == EINVAL) {
                fprintf(stderr, "[server] avviso: MQ rimossa, termino.\n");
                break;
            }

            fprintf(stderr, "[server] errore msgrcv: %s\n", strerror(errno));
            continue;
        }
        // --- SHUTDOWN ---
        if (req.op == OP_SHUTDOWN) {
            response_msg_t resp;
            memset(&resp, 0, sizeof(resp));
            resp.mtype = req.pid;
            resp.status = 0;

            if (msgsnd_retry(g_mqid, &resp, sizeof(resp) - sizeof(long), 0) == -1) {
                fprintf(stderr, "[server] avviso: invio risposta SHUTDOWN fallito: %s\n",
                        strerror(errno));
            }

            printf("[server] richiesta di shutdown ricevuta dal client pid=%d\n", req.pid);

            g_stop = 1;
            break;
        }
    // --- SETMAX ---
        if (req.op == OP_SETMAX) {
            response_msg_t resp;
            memset(&resp, 0, sizeof(resp));
            resp.mtype = req.pid;

            if (req.size == 0) {
                resp.status = -1;
                snprintf(resp.err, sizeof(resp.err), "Valore non valido (0)");
            } else {
                max_children = (sig_atomic_t)req.size;
                resp.status = 0;
                snprintf(resp.hash_hex, sizeof(resp.hash_hex),
                        "Nuovo limite impostato: %d", (int)max_children);

                sem_recalibrate();

                
                try_dispatch_pending();

                printf("[server] nuovo max_children=%d (attivi=%d, pendenti=%s)\n",
                    (int)max_children,
                    (int)current_children,
                    queue_empty() ? "0" : ">=1");
            }

            if (msgsnd_retry(g_mqid, &resp, sizeof(resp) - sizeof(long), 0) == -1) {
                fprintf(stderr, "[server] avviso: invio risposta SETMAX fallito: %s\n",
                        strerror(errno));
            }

            continue;
        }


        // --- STATUS ---
        if (req.op == OP_STATUS) {
            response_msg_t resp;
            memset(&resp, 0, sizeof(resp));
            resp.mtype = req.pid;
            resp.status = 0;

            size_t pending_count = queue_count();
            const char *policy;

            if (g_policy == POLICY_SJF) {
                policy = "SJF";
            } else {
                policy = "FCFS";
            }

            snprintf(resp.err, sizeof(resp.err),
                    "policy=%s;active=%d;max=%d;pending=%zu",
                    policy,
                    (int)current_children,
                    (int)max_children,
                    pending_count);
            queue_collect_sizes(resp.hash_hex, sizeof(resp.hash_hex), 8);

            if (msgsnd_retry(g_mqid, &resp, sizeof(resp) - sizeof(long), 0) == -1) {
                fprintf(stderr, "[server] avviso: invio risposta STATUS fallito: %s\n",
                        strerror(errno));
            }

            continue;
        }


        // --- HASH ---
        if (req.op == OP_HASH) {
            if (sem_try_take_slot()) {
                pid_t cpid = fork();
                if (cpid < 0) {
                    LOG_ERR("fork (immediate) -> enqueue: %s", strerror(errno));
                    queue_insert(&req);
                    sem_release_slot();
                    continue;
                }
                if (cpid == 0) {
                    process_request_child(&req);
                }
                current_children++;
            } else {

                queue_insert(&req);
            }
            continue;
        }
        {
            response_msg_t resp; memset(&resp, 0, sizeof(resp));
            resp.mtype = req.pid;
            resp.status = -1;
            snprintf(resp.err, sizeof(resp.err), "Operazione non supportata (%d)", (int)req.op);
            if (msgsnd_retry(g_mqid, &resp, sizeof(resp) - sizeof(long), 0) == -1)
                LOG_WARN("msgsnd(resp unknown): %s", strerror(errno));
        }
    }

    int status;
    while (waitpid(-1, &status, 0) > 0) { /* attendo tutti i figli */ }

    while (!queue_empty()) {
        request_msg_t drop;
        (void)queue_pop(&drop);
    }

    if (g_mqid != -1) {
        if (msgctl(g_mqid, IPC_RMID, NULL) == -1) {
            fprintf(stderr, "[server] errore: impossibile rimuovere MQ: %s\n",
                    strerror(errno));
        } else {
            printf("[server] MQ rimossa.\n");
        }
        g_mqid = -1;
    }

    if (g_semid != -1) {
        if (semctl(g_semid, 0, IPC_RMID) == -1) {
            fprintf(stderr, "[server] errore: impossibile rimuovere SEM: %s\n",
                    strerror(errno));
        } else {
            printf("[server] SEM rimossa.\n");
        }
        g_semid = -1;
    }


    LOG_INFO("Chiusura.");
    return 0;
}
