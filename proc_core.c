#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/types.h>

/* ------------------------------------------------------------------ */
/* Data structure (Story #2)                                           */
/* ------------------------------------------------------------------ */
typedef struct {
    int pid;
    int ppid;
    char name[256];
    char state;                  /* R, S, D, T, Z ... */
    unsigned long long cpu_ticks; /* utime + stime, in clock ticks */
    long vmrss_kb;               /* resident memory, 0 for kernel threads */
    int threads;
} ProcessInfo;

/* ------------------------------------------------------------------ */
/* JSON helpers                                                        */
/* ------------------------------------------------------------------ */
static void json_print_string(const char *s)
{
    putchar('"');
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        switch (c) {
        case '"':  fputs("\\\"", stdout); break;
        case '\\': fputs("\\\\", stdout); break;
        case '\n': fputs("\\n", stdout);  break;
        case '\r': fputs("\\r", stdout);  break;
        case '\t': fputs("\\t", stdout);  break;
        default:
            if (c < 0x20)
                printf("\\u%04x", c);
            else
                putchar(c);
        }
    }
    putchar('"');
}

static const char *errno_name(int e)
{
    switch (e) {
    case EPERM:  return "EPERM";
    case ESRCH:  return "ESRCH";
    case EACCES: return "EACCES";
    case EINVAL: return "EINVAL";
    case ENOENT: return "ENOENT";
    case ENOMEM: return "ENOMEM";
    default:     return "EUNKNOWN";
    }
}

/* Print {"ok":false,"error":"<code>","message":"<text>"} and return 1. */
static int json_error(const char *code, const char *message)
{
    printf("{\"ok\":false,\"error\":");
    json_print_string(code);
    printf(",\"message\":");
    json_print_string(message);
    printf("}\n");
    return 1;
}

static int json_errno_error(int e)
{
    return json_error(errno_name(e), strerror(e));
}

/* ------------------------------------------------------------------ */
/* Reading /proc (Stories #1 and #2)                                   */
/* ------------------------------------------------------------------ */
static int is_all_digits(const char *s)
{
    if (*s == '\0')
        return 0;
    for (; *s; s++)
        if (!isdigit((unsigned char)*s))
            return 0;
    return 1;
}

/* Fill p from /proc/<pid>/stat and /proc/<pid>/status.
 * Returns 0 on success, -1 if the process vanished or data is unreadable
 * (the caller then simply skips this PID). */
static int read_process(int pid, ProcessInfo *p)
{
    char path[64];
    char line[1024];
    FILE *f;

    memset(p, 0, sizeof *p);
    p->pid = pid;

    /* --- /proc/<pid>/stat ------------------------------------------- */
    snprintf(path, sizeof path, "/proc/%d/stat", pid);
    f = fopen(path, "r");
    if (f == NULL)
        return -1;                       /* process disappeared mid-scan */
    if (fgets(line, sizeof line, f) == NULL) {
        fclose(f);
        return -1;
    }
    fclose(f);

    /* The name is in parentheses and may itself contain spaces or ')'.
     * So take the text between the first '(' and the LAST ')'. */
    char *open = strchr(line, '(');
    char *close = strrchr(line, ')');
    if (open == NULL || close == NULL || close < open)
        return -1;
    size_t len = (size_t)(close - open - 1);
    if (len >= sizeof p->name)
        len = sizeof p->name - 1;
    memcpy(p->name, open + 1, len);
    p->name[len] = '\0';

    unsigned long long utime = 0, stime = 0;
    int n = sscanf(close + 1,
                   " %c %d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu",
                   &p->state, &p->ppid, &utime, &stime);
    if (n != 4)
        return -1;
    p->cpu_ticks = utime + stime;

    /* --- /proc/<pid>/status ----------------------------------------- */
    snprintf(path, sizeof path, "/proc/%d/status", pid);
    f = fopen(path, "r");
    if (f == NULL)
        return -1;
    p->threads = 1;
    while (fgets(line, sizeof line, f) != NULL) {
        if (strncmp(line, "VmRSS:", 6) == 0)
            sscanf(line + 6, " %ld", &p->vmrss_kb);
        else if (strncmp(line, "Threads:", 8) == 0)
            sscanf(line + 8, " %d", &p->threads);
    }
    fclose(f);
    return 0;
}

/* Scan /proc and return a malloc'd array (caller frees). */
static int scan_processes(ProcessInfo **out, size_t *count)
{
    DIR *d = opendir("/proc");
    if (d == NULL)
        return -1;

    size_t cap = 128, n = 0;
    ProcessInfo *arr = malloc(cap * sizeof *arr);
    if (arr == NULL) {
        closedir(d);
        errno = ENOMEM;
        return -1;
    }

    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!is_all_digits(de->d_name))
            continue;
        if (n == cap) {                         /* grow with realloc */
            cap *= 2;
            ProcessInfo *tmp = realloc(arr, cap * sizeof *arr);
            if (tmp == NULL) {
                free(arr);
                closedir(d);
                errno = ENOMEM;
                return -1;
            }
            arr = tmp;
        }
        if (read_process(atoi(de->d_name), &arr[n]) == 0)
            n++;                                /* skip vanished PIDs */
    }
    closedir(d);
    *out = arr;
    *count = n;
    return 0;
}

static int cmd_list(void)
{
    ProcessInfo *procs = NULL;
    size_t n = 0;

    if (scan_processes(&procs, &n) != 0)
        return json_errno_error(errno);

    printf("{\"ok\":true,\"count\":%zu,\"processes\":[", n);
    for (size_t i = 0; i < n; i++) {
        printf("%s{\"pid\":%d,\"ppid\":%d,\"name\":", i ? "," : "",
               procs[i].pid, procs[i].ppid);
        json_print_string(procs[i].name);
        printf(",\"state\":\"%c\",\"cpu_ticks\":%llu,\"vmrss_kb\":%ld,"
               "\"threads\":%d}",
               procs[i].state, procs[i].cpu_ticks, procs[i].vmrss_kb,
               procs[i].threads);
    }
    printf("]}\n");

    free(procs);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Argument parsing                                                    */
/* ------------------------------------------------------------------ */
static int parse_long(const char *s, long *out)
{
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0')
        return -1;
    *out = v;
    return 0;
}

static int parse_pid(const char *s, pid_t *pid)
{
    long v;
    if (parse_long(s, &v) != 0 || v <= 0 || v > 4194304)
        return -1;
    *pid = (pid_t)v;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Signals (Story #3)                                                  */
/* ------------------------------------------------------------------ */
static const struct {
    const char *name;
    int sig;
} SIGNAL_TABLE[] = {
    {"SIGTERM", SIGTERM},
    {"SIGKILL", SIGKILL},
    {"SIGSTOP", SIGSTOP},
    {"SIGCONT", SIGCONT},
};

static int cmd_signal(const char *pid_str, const char *sig_str)
{
    pid_t pid;
    if (parse_pid(pid_str, &pid) != 0)
        return json_error("EINVAL", "pid must be a positive integer");

    int sig = -1;
    const char *sig_name = NULL;
    for (size_t i = 0; i < sizeof SIGNAL_TABLE / sizeof SIGNAL_TABLE[0]; i++) {
        const char *nm = SIGNAL_TABLE[i].name;
        /* accept "SIGTERM" or "TERM", any letter case */
        if (strcasecmp(sig_str, nm) == 0 || strcasecmp(sig_str, nm + 3) == 0) {
            sig = SIGNAL_TABLE[i].sig;
            sig_name = nm;
            break;
        }
    }
    if (sig < 0)
        return json_error("EINVAL",
                          "signal must be SIGTERM, SIGKILL, SIGSTOP or SIGCONT");

    if (kill(pid, sig) == -1)
        return json_errno_error(errno);

    printf("{\"ok\":true,\"action\":\"signal\",\"pid\":%d,\"signal\":\"%s\"}\n",
           (int)pid, sig_name);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Priority (Story #4)                                                 */
/* ------------------------------------------------------------------ */
static int cmd_renice(const char *pid_str, const char *nice_str)
{
    pid_t pid;
    long nice_val;

    if (parse_pid(pid_str, &pid) != 0)
        return json_error("EINVAL", "pid must be a positive integer");
    if (parse_long(nice_str, &nice_val) != 0 || nice_val < -20 || nice_val > 19)
        return json_error("EINVAL", "nice value must be an integer from -20 to 19");

    if (setpriority(PRIO_PROCESS, (id_t)pid, (int)nice_val) == -1)
        return json_errno_error(errno);

    printf("{\"ok\":true,\"action\":\"renice\",\"pid\":%d,\"nice\":%ld}\n",
           (int)pid, nice_val);
    return 0;
}

/* ------------------------------------------------------------------ */
int main(int argc, char *argv[])
{
    if (argc == 2 && strcmp(argv[1], "--list") == 0)
        return cmd_list();
    if (argc == 4 && strcmp(argv[1], "--signal") == 0)
        return cmd_signal(argv[2], argv[3]);
    if (argc == 4 && strcmp(argv[1], "--renice") == 0)
        return cmd_renice(argv[2], argv[3]);

    return json_error("USAGE",
                      "usage: proc_core --list | --signal <pid> <SIGNAL> | "
                      "--renice <pid> <nice>");
}
