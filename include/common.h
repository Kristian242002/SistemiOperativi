#ifndef COMMON_H
#define COMMON_H
#include <sys/types.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>

// --- Parametri progetto ---
#define MQ_PROJ_ID   'Q'    
#define MQ_PATH      "."    
#define HASH_HEX_LEN 65     

// --- Operazioni supportate ---
typedef enum {
    OP_HASH     = 1,  // calcolo hash
    OP_SHUTDOWN = 2,  // spegnimento
    OP_SETMAX   = 3,  // modifica limite processi concorrenti
    OP_STATUS   = 4   // interrogazione stato server
} op_t;

// --- Messaggi su coda ---
typedef struct {
    long   mtype;     
    pid_t  pid;     
    int    shmid;     
    size_t size;     
    op_t   op;        
} request_msg_t;

typedef struct {
    long  mtype;                   
    int   status;                 
    char  hash_hex[HASH_HEX_LEN];  
    char  err[128];              
} response_msg_t;

#endif 
