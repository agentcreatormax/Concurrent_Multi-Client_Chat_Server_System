# Makefile — place at project root (same dir as src/ scripts/ target/ README.md)
# Builds executables into target/

CC := gcc
CFLAGS := -O2 -g -Wall
SRCDIR := src/multi_client_handling
TARGETDIR := target

# Source filenames (adjust if your files live elsewhere or have different names)
SRCS := fork_server.c thread_server.c select_server.c discovery_server.c tcp_client.c
EXES := fork_server thread_server select_server discovery_server tcp_client

THREAD_LIB := -pthread

.PHONY: all clean

all: $(TARGETDIR) $(patsubst %, $(TARGETDIR)/%, $(EXES))

$(TARGETDIR):
	mkdir -p $(TARGETDIR)

$(TARGETDIR)/fork_server: $(SRCDIR)/fork_server.c
	$(CC) $(CFLAGS) -o $@ $<

$(TARGETDIR)/thread_server: $(SRCDIR)/thread_server.c
	$(CC) $(CFLAGS) -o $@ $< $(THREAD_LIB)

$(TARGETDIR)/select_server: $(SRCDIR)/select_server.c
	$(CC) $(CFLAGS) -o $@ $<

$(TARGETDIR)/discovery_server: $(SRCDIR)/discovery_server.c
	$(CC) $(CFLAGS) -o $@ $<

$(TARGETDIR)/tcp_client: $(SRCDIR)/tcp_client.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -rf $(TARGETDIR)/* || true