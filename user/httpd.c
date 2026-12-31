// User-space static HTTP server serving /www (boot service "httpd", :8080).
// GET/HEAD, index.html for directories, common MIME types, path-traversal
// protection. Runs as uid 1000 (demo), so /www must be writable by that user
// for publishing pages (kernel fs_init makes the default /www demo-owned).
#include "lib/libk.h"

#define DOC_ROOT "/www"
#define REQ_MAX  2048

static const char* default_index =
    "<!doctype html><html><head><meta charset=\"utf-8\">"
    "<title>KnitOS</title></head><body>"
    "<h1>KnitOS HTTP server</h1>"
    "<p>Serving files from <code>/www</code>.</p>"
    "<p>Upload HTML with <code>sftp demo@host:/www/</code> or edit with "
    "<code>nano /www/index.html</code>.</p>"
    "</body></html>\n";

static const char* last_dot(const char* s) {
    const char* d = 0;
    for (; *s; s++) if (*s == '.') d = s;
    return d;
}
static char lower_ch(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}
static const char* content_type(const char* path) {
    const char* dot = last_dot(path);
    if (!dot) return "application/octet-stream";
    char ext[8];
    int i = 0;
    dot++;
    while (*dot && i < (int)sizeof(ext) - 1) ext[i++] = lower_ch(*dot++);
    ext[i] = 0;
    if (!strcmp(ext, "html") || !strcmp(ext, "htm")) return "text/html; charset=utf-8";
    if (!strcmp(ext, "css")) return "text/css; charset=utf-8";
    if (!strcmp(ext, "js")) return "application/javascript; charset=utf-8";
    if (!strcmp(ext, "json")) return "application/json; charset=utf-8";
    if (!strcmp(ext, "txt")) return "text/plain; charset=utf-8";
    if (!strcmp(ext, "xml")) return "application/xml; charset=utf-8";
    if (!strcmp(ext, "svg")) return "image/svg+xml";
    if (!strcmp(ext, "png")) return "image/png";
    if (!strcmp(ext, "jpg") || !strcmp(ext, "jpeg")) return "image/jpeg";
    if (!strcmp(ext, "gif")) return "image/gif";
    if (!strcmp(ext, "ico")) return "image/x-icon";
    if (!strcmp(ext, "webp")) return "image/webp";
    if (!strcmp(ext, "woff2")) return "font/woff2";
    if (!strcmp(ext, "woff")) return "font/woff";
    if (!strcmp(ext, "ttf")) return "font/ttf";
    if (!strcmp(ext, "otf")) return "font/otf";
    if (!strcmp(ext, "mp4")) return "video/mp4";
    if (!strcmp(ext, "webm")) return "video/webm";
    if (!strcmp(ext, "wasm")) return "application/wasm";
    return "application/octet-stream";
}

/* Отклоняем сегменты ".." и обратные слэши (path traversal). */
static int path_safe(const char* p) {
    if (strchr(p, '\\')) return 0;
    const char* q = p;
    while (*q) {
        while (*q == '/') q++;
        const char* s = q;
        while (*q && *q != '/') q++;
        int len = (int)(q - s);
        if (len == 2 && s[0] == '.' && s[1] == '.') return 0;
    }
    return 1;
}
static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static int url_decode(const char* in, char* out, int cap) {
    int j = 0;
    for (int i = 0; in[i]; i++) {
        char c = in[i];
        if (c == '%') {
            int h = hexval(in[i + 1]);
            int l = h >= 0 ? hexval(in[i + 2]) : -1;
            if (h < 0 || l < 0) return -1;
            c = (char)((h << 4) | l);
            i += 2;
        }
        if (j >= cap - 1) return -1;
        if (c == 0) return -1;
        out[j++] = c;
    }
    out[j] = 0;
    return 0;
}

static int send_all(int fd, const void* data, unsigned long n) {
    const char* p = (const char*)data;
    unsigned long sent = 0;
    while (sent < n) {
        long r = sys_send(fd, p + sent, n - sent);
        if (r <= 0) return -1;
        sent += (unsigned long)r;
    }
    return 0;
}
static void send_error(int c, int code, const char* reason, int head) {
    char body[96];
    int bl = snprintf(body, sizeof(body), "%d %s\n", code, reason);
    char hdr[256];
    int hl = snprintf(hdr, sizeof(hdr),
                      "HTTP/1.1 %d %s\r\n"
                      "Content-Type: text/plain; charset=utf-8\r\n"
                      "Content-Length: %d\r\n"
                      "Connection: close\r\n\r\n",
                      code, reason, bl);
    if (send_all(c, hdr, (unsigned long)hl) == 0 && !head)
        send_all(c, body, (unsigned long)bl);
}

static int has_suffix(const char* s, const char* suf) {
    int n = (int)strlen(s), m = (int)strlen(suf);
    if (m > n) return 0;
    return strcmp(s + n - m, suf) == 0;
}

/* Run a Lua CGI script. The child sees CGI/1.1 environment and stdout is
   captured through a pipe; its output becomes the HTTP response. */
static void run_cgi(int c, const char* filepath, const char* script_name,
                    const char* query, const char* method, int head) {
    static char envbuf[10][256];
    const char* ev[11];
    int ne = 0;
    snprintf(envbuf[0], sizeof(envbuf[0]), "GATEWAY_INTERFACE=CGI/1.1");
    ev[ne++] = envbuf[0];
    snprintf(envbuf[1], sizeof(envbuf[1]), "REQUEST_METHOD=%s", method);
    ev[ne++] = envbuf[1];
    snprintf(envbuf[2], sizeof(envbuf[2]), "QUERY_STRING=%s", query ? query : "");
    ev[ne++] = envbuf[2];
    snprintf(envbuf[3], sizeof(envbuf[3]), "SCRIPT_NAME=%s", script_name);
    ev[ne++] = envbuf[3];
    snprintf(envbuf[4], sizeof(envbuf[4]), "SCRIPT_FILENAME=%s", filepath);
    ev[ne++] = envbuf[4];
    snprintf(envbuf[5], sizeof(envbuf[5]), "SERVER_PROTOCOL=HTTP/1.1");
    ev[ne++] = envbuf[5];
    snprintf(envbuf[6], sizeof(envbuf[6]), "SERVER_SOFTWARE=KnitOS");
    ev[ne++] = envbuf[6];
    snprintf(envbuf[7], sizeof(envbuf[7]), "REMOTE_ADDR=127.0.0.1");
    ev[ne++] = envbuf[7];
    ev[ne] = 0;
    int pfd[2];
    if (sys_pipe(pfd) < 0) {
        send_error(c, 500, "Internal Server Error", head);
        return;
    }
    long pid = sys_fork();
    if (pid == 0) {
        sys_close(pfd[0]);
        sys_dup2(pfd[1], 1);
        sys_close(pfd[1]);
        int dn = (int)sys_open("/dev/null", O_WRONLY, 0);
        if (dn >= 0) { sys_dup2(dn, 2); sys_close(dn); }
        else sys_close(2);
        char* av[3];
        av[0] = (char*)"/tmp/lua.elf";
        av[1] = (char*)filepath;
        av[2] = 0;
        sys_execve("/tmp/lua.elf", av, (char* const*)ev);
        sys_exit(127);
    }
    sys_close(pfd[1]);
    if (pid < 0) {
        sys_close(pfd[0]);
        send_error(c, 500, "Internal Server Error", head);
        return;
    }
    static char out[32768];
    int total = 0;
    while (total < (int)sizeof(out) - 1) {
        long r = sys_read(pfd[0], out + total, (unsigned long)(sizeof(out) - 1 - total));
        if (r <= 0) break;
        total += (int)r;
    }
    sys_close(pfd[0]);
    int wst = 0;
    sys_waitpid((int)pid, &wst);
    if (total <= 0) {
        send_error(c, 500, "Internal Server Error", head);
        return;
    }
    if (memcmp(out, "HTTP/", 5) == 0) {
        send_all(c, out, (unsigned long)total);
    } else {
        char hdr[64];
        int hl = snprintf(hdr, sizeof(hdr), "HTTP/1.1 200 OK\r\n");
        send_all(c, hdr, (unsigned long)hl);
        send_all(c, out, (unsigned long)total);
    }
}

static int parse_request(const char* req, char* method, int mcap,
                         char* rawpath, int pcap) {
    const char* p = req;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    int m = 0;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && m < mcap - 1)
        method[m++] = *p++;
    method[m] = 0;
    while (*p == ' ' || *p == '\t') p++;
    int n = 0;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && n < pcap - 1)
        rawpath[n++] = *p++;
    rawpath[n] = 0;
    if (m == 0 || n == 0 || rawpath[0] != '/') return -1;
    return 0;
}

int main(int argc, char** argv) {
    int port = 8080;
    if (argc > 1 && argv[1][0]) {
        int p = 0, ok = 1;
        for (const char* s = argv[1]; *s; s++) {
            if (*s < '0' || *s > '9') { ok = 0; break; }
            p = p * 10 + (*s - '0');
            if (p > 65535) { ok = 0; break; }
        }
        if (ok && p > 0) port = p;
    }
    sys_mkdir(DOC_ROOT);
    struct stat st;
    if (sys_stat(DOC_ROOT "/index.html", &st) < 0) {
        int f = (int)sys_open(DOC_ROOT "/index.html", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (f >= 0) {
            int off = 0, n = (int)strlen(default_index);
            while (off < n) {
                long w = sys_write(f, default_index + off, (unsigned long)(n - off));
                if (w <= 0) break;
                off += (int)w;
            }
            sys_close(f);
        }
    }

    int fd = (int)sys_socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return 1;
    struct sockaddr_in addr;
    addr.sin_family = AF_INET;
    addr.sin_port = (unsigned short)port;
    addr.sin_addr = 0;
    if (sys_bind(fd, &addr) < 0) return 1;
    if (sys_listen(fd, 8) < 0) return 1;

    for (;;) {
        int c = (int)sys_accept(fd, 10000);
        if (c < 0) continue;
        char req[REQ_MAX];
        int n = 0;
        req[0] = 0;
        while (n < (int)sizeof(req) - 1) {
            long r = sys_recv(c, req + n, (unsigned long)(sizeof(req) - 1 - n), 3000);
            if (r <= 0) break;
            n += (int)r;
            req[n] = 0;
            if (strstr(req, "\r\n\r\n") || strstr(req, "\n\n")) break;
        }
        if (n <= 0) { sys_sock_close(c); continue; }

        char method[8], raw[256];
        if (parse_request(req, method, sizeof(method), raw, sizeof(raw)) != 0) {
            send_error(c, 400, "Bad Request", 0);
            sys_sock_close(c);
            continue;
        }
        int head = !strcmp(method, "HEAD");
        if (strcmp(method, "GET") != 0 && !head) {
            send_error(c, 405, "Method Not Allowed", 0);
            sys_sock_close(c);
            continue;
        }
        char query[256];
        query[0] = 0;
        char* q = strchr(raw, '?');
        if (q) {
            strncpy(query, q + 1, sizeof(query) - 1);
            query[sizeof(query) - 1] = 0;
            *q = 0;
        }
        char decoded[256];
        decoded[0] = 0;
        if (url_decode(raw, decoded, sizeof(decoded)) != 0 || decoded[0] != '/') {
            send_error(c, 400, "Bad Request", head);
            sys_sock_close(c);
            continue;
        }
        if (!path_safe(decoded)) {
            send_error(c, 403, "Forbidden", head);
            sys_sock_close(c);
            continue;
        }

        char filepath[320];
        if (strcmp(decoded, "/") == 0) {
            snprintf(filepath, sizeof(filepath), DOC_ROOT "/index.html");
        } else {
            snprintf(filepath, sizeof(filepath), DOC_ROOT "%s", decoded);
        }
        struct stat fst;
        if (sys_stat(filepath, &fst) == 0 && (fst.flags & FS_FLAG_DIRECTORY)) {
            int l = (int)strlen(filepath);
            if (l > 0 && filepath[l - 1] != '/' && l + 1 < (int)sizeof(filepath))
                strcat(filepath, "/");
            if ((int)strlen(filepath) + 10 < (int)sizeof(filepath))
                strcat(filepath, "index.html");
        }
        if (sys_stat(filepath, &fst) != 0 || (fst.flags & FS_FLAG_DIRECTORY)) {
            send_error(c, 404, "Not Found", head);
            sys_sock_close(c);
            continue;
        }
        if (has_suffix(filepath, ".lua")) {
            run_cgi(c, filepath, decoded, query, method, head);
            sys_sock_close(c);
            continue;
        }
        int f = (int)sys_open(filepath, O_RDONLY, 0);
        if (f < 0) {
            send_error(c, 403, "Forbidden", head);
            sys_sock_close(c);
            continue;
        }
        char hdr[320];
        int hl = snprintf(hdr, sizeof(hdr),
                          "HTTP/1.1 200 OK\r\n"
                          "Content-Type: %s\r\n"
                          "Content-Length: %u\r\n"
                          "Connection: close\r\n"
                          "Cache-Control: no-cache\r\n\r\n",
                          content_type(filepath), (unsigned int)fst.size);
        if (send_all(c, hdr, (unsigned long)hl) == 0 && !head) {
            char buf[2048];
            unsigned int remain = fst.size;
            while (remain > 0) {
                unsigned int want = remain > (unsigned int)sizeof(buf)
                                        ? (unsigned int)sizeof(buf) : remain;
                long r = sys_read(f, buf, want);
                if (r <= 0) break;
                if (send_all(c, buf, (unsigned long)r) != 0) break;
                remain -= (unsigned int)r;
            }
        }
        sys_close(f);
        sys_sock_close(c);
    }
    return 0;
}
