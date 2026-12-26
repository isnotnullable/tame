/* Commands to a running server, over the RCON protocol and only on this PC. */
#define WIN32_LEAN_AND_MEAN
#ifndef _CRT_SECURE_NO_WARNINGS
#  define _CRT_SECURE_NO_WARNINGS
#endif
#include <winsock2.h>
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "launcher.h"

void rcon_init(void) {
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
}

static int send_all(SOCKET s, const char *p, int n) {
    while (n > 0) {
        const int k = send(s, p, n, 0);
        if (k <= 0) return 0;
        p += k;
        n -= k;
    }
    return 1;
}

static int recv_all(SOCKET s, char *p, int n) {
    while (n > 0) {
        const int k = recv(s, p, n, 0);
        if (k <= 0) return 0;
        p += k;
        n -= k;
    }
    return 1;
}

/* A length, an id, a type, the text and two zeros. Numbers are little-endian,
 * as they are on every PC. */
static int rcon_send(SOCKET s, int id, int type, const char *text) {
    char packet[512];
    const int n = (int)strlen(text), size = n + 10;
    if (size + 4 > (int)sizeof packet) return 0;
    memcpy(packet, &size, 4);
    memcpy(packet + 4, &id, 4);
    memcpy(packet + 8, &type, 4);
    memcpy(packet + 12, text, (size_t)n);
    packet[12 + n] = packet[13 + n] = 0;
    return send_all(s, packet, size + 4);
}

static int rcon_receive(SOCKET s, int *id, int *type, char *text, size_t cap) {
    int size;
    size_t n;
    char *body;
    if (!recv_all(s, (char *)&size, 4) || size < 10 || size > 1024 * 1024) return 0;
    body = (char *)malloc((size_t)size + 1);
    if (!body) return 0;
    if (!recv_all(s, body, size)) { free(body); return 0; }
    body[size] = 0;
    memcpy(id, body, 4);
    memcpy(type, body + 4, 4);
    n = strlen(body + 8);
    if (n >= cap) n = cap - 1;
    memcpy(text, body + 8, n);
    text[n] = 0;
    free(body);
    return 1;
}

Rcon rcon_open(int port, const char *password, char *error, size_t cap) {
    struct sockaddr_in at;
    DWORD wait = 60000;                     /* saving a big world takes a while */
    char text[256];
    int id, type, i;
    const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

    if (s == INVALID_SOCKET) { snprintf(error, cap, "Windows could not open a connection."); return 0; }
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&wait, sizeof wait);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&wait, sizeof wait);
    memset(&at, 0, sizeof at);
    at.sin_family = AF_INET;
    at.sin_port = htons((u_short)port);
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&at, sizeof at)) {
        snprintf(error, cap, "The server does not take commands yet. It may still be starting, or it was not started by this launcher.");
        closesocket(s);
        return 0;
    }
    if (rcon_send(s, 1, 3, password)) {
        for (i = 0; i < 8 && rcon_receive(s, &id, &type, text, sizeof text); i++) {
            if (type != 2) continue;        /* an empty reply comes before the answer */
            if (id == 1) return (Rcon)s;
            snprintf(error, cap, "The server did not accept the admin password it was started with.");
            closesocket(s);
            return 0;
        }
    }
    snprintf(error, cap, "The server did not answer.");
    closesocket(s);
    return 0;
}

int rcon_ask(Rcon r, const char *command, char *reply, size_t cap) {
    static volatile LONG last = 1;
    const SOCKET s = (SOCKET)r;
    const int id = (int)(InterlockedIncrement(&last) & 0xffffff);
    int got, type, i;
    if (!rcon_send(s, id, 2, command)) return 0;
    for (i = 0; i < 64; i++) {              /* others in between are signs of life */
        if (!rcon_receive(s, &got, &type, reply, cap)) return 0;
        if (got == id) return 1;
    }
    return 0;
}

static int has_saved(const char *text) {
    for (; *text; text++) if (!_strnicmp(text, "saved", 5)) return 1;
    return 0;
}

void rcon_close(Rcon r) { if (r) closesocket((SOCKET)r); }

int rcon_save_world(Rcon r, char *error, size_t cap) {
    char reply[256];
    if (!rcon_ask(r, "SaveWorld", reply, sizeof reply)) {
        snprintf(error, cap, "The server did not say that it saved the world.");
        return 0;
    }
    if (has_saved(reply)) return 1;
    snprintf(error, cap, "The server did not say that it saved the world. It said: %.100s", reply);
    return 0;
}
