CC      := gcc
CFLAGS  := -std=c11 -Wall -Wextra -O2 -D_POSIX_C_SOURCE=200809L
LDFLAGS := -lcrypto

INCDIR  := include
SRCDIR  := src
BINDIR  := bin

# Sorgenti
SRC_SERVER       := $(SRCDIR)/server.c $(SRCDIR)/sha_utils.c
SRC_CLIENT       := $(SRCDIR)/client.c $(SRCDIR)/sha_utils.c
SRC_CLIENTLIMIT  := $(SRCDIR)/client_limit.c
SRC_CLIENTSTATUS := $(SRCDIR)/client_status.c

# Oggetti
OBJ_SERVER       := $(SRC_SERVER:.c=.o)
OBJ_CLIENT       := $(SRC_CLIENT:.c=.o)
OBJ_CLIENTLIMIT  := $(SRC_CLIENTLIMIT:.c=.o)
OBJ_CLIENTSTATUS := $(SRC_CLIENTSTATUS:.c=.o)

.PHONY: all clean mrproper dirs

all: dirs server client clientlimit clientstatus

dirs:
	@mkdir -p $(BINDIR)

# Build target
server: $(OBJ_SERVER)
	$(CC) $(CFLAGS) -I$(INCDIR) $^ -o $(BINDIR)/server $(LDFLAGS)

client: $(OBJ_CLIENT)
	$(CC) $(CFLAGS) -I$(INCDIR) $^ -o $(BINDIR)/client $(LDFLAGS)

clientlimit: $(OBJ_CLIENTLIMIT)
	$(CC) $(CFLAGS) -I$(INCDIR) $^ -o $(BINDIR)/client_limit $(LDFLAGS)

clientstatus: $(OBJ_CLIENTSTATUS)
	$(CC) $(CFLAGS) -I$(INCDIR) $^ -o $(BINDIR)/client_status $(LDFLAGS)

# Regole oggetti generiche
$(SRCDIR)/%.o: $(SRCDIR)/%.c $(INCDIR)/common.h
	$(CC) $(CFLAGS) -I$(INCDIR) -c $< -o $@

# Pulizia
clean:
	rm -rf $(BINDIR) $(SRCDIR)/*.o

mrproper: clean
	rm -f *~ core
