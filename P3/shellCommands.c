// Autor1: Pablo Bea Dopazo login: pablo.bea.dopazo
// Autor2: Szymon Arthur Zieba Glaz login: szymon.zieba

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <pwd.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/mman.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#include "dynamicList.h"
#include "shellCommands.h"

int matchByFd(const void *item, const void *key) {
    const struct OpenFile *f = item;
    return f->fd == *(const int *)key;
}

/* ───────────────────── GESTIÓN DE FICHEROS ABIERTOS ───────────────────── */

void LiberaOpenFile(void *ptr) {
    OpenFile of = (OpenFile)ptr;

    if (of != NULL) {
        if (of->filename != NULL) {
            free(of->filename);
        }
        free(of);
    }
}

bool AñadirAFicherosAbiertos(int fd, int mode, const char *name, tList *FicherosAbiertos, bool IsMapped) {
    OpenFile NewFile = (OpenFile)malloc(sizeof(struct OpenFile));
    if (NewFile == NULL)
        return false;

    NewFile->fd = fd;
    NewFile->IsMapped = IsMapped;

    if (IsMapped) {
        size_t len = strlen(name) + strlen("Mapeo de ") + 1;
        NewFile->filename = malloc(len);

        if (NewFile->filename != NULL)
            snprintf(NewFile->filename, len, "Mapeo de %s", name);
    } else {
        NewFile->filename = strdup(name);
    }

    if (NewFile->filename == NULL) {
        free(NewFile);
        return false;
    }

    NewFile->flags = mode;

    if (!insertItem(NewFile, LNULL, FicherosAbiertos)) {
        free(NewFile->filename);
        free(NewFile);
        return false;
    }

    return true;
}

void FormatoModo(int flags, char *buf, size_t size) {
    buf[0] = '\0';
    int acc = flags & O_ACCMODE;

    if (acc == O_RDONLY)
        strncat(buf, "O_RDONLY", size - strlen(buf) - 1);
    else if (acc == O_WRONLY)
        strncat(buf, "O_WRONLY", size - strlen(buf) - 1);
    else if (acc == O_RDWR)
        strncat(buf, "O_RDWR", size - strlen(buf) - 1);

    if (flags & O_CREAT)
        strncat(buf, " | O_CREAT", size - strlen(buf) - 1);
    if (flags & O_EXCL)
        strncat(buf, " | O_EXCL", size - strlen(buf) - 1);
    if (flags & O_APPEND)
        strncat(buf, " | O_APPEND", size - strlen(buf) - 1);
    if (flags & O_TRUNC)
        strncat(buf, " | O_TRUNC", size - strlen(buf) - 1);
}

void ListarFicherosAbiertos(tList list) {
    for (tPosL p = first(list); p != LNULL; p = next(p, list)) {
        OpenFile file = getItem(p, list);

        if (file != NULL) {
            char modostr[128];
            FormatoModo(file->flags, modostr, sizeof(modostr));

            off_t offset = lseek(file->fd, 0, SEEK_CUR);

            if (offset == -1) {
                printf("descriptor: %d, offset: ( ) -> %s %s\n",
                       file->fd, file->filename, modostr);
            } else {
                printf("descriptor: %d, offset: (%lld) -> %s %s\n",
                       file->fd, (long long)offset,
                       file->filename, modostr);
            }
        }
    }
}

void InicializarFicherosAbiertos(tList *FicherosAbiertos) {
    const char *names[] = {"entrada estandar", "salida estandar", "error estandar"};
    createEmptyList(FicherosAbiertos);
    int fds[] = {0, 1, 2};

    for (int i = 0; i < 3; i++) {
        int flags = fcntl(fds[i], F_GETFL);
        if (flags != -1) {
            AñadirAFicherosAbiertos(fds[i], flags, names[i], FicherosAbiertos, false);
        }
    }
}

void VaciarFicherosAbiertos(tList *FicherosAbiertos) {
    deleteListWithData(FicherosAbiertos, LiberaOpenFile);
}

/* ───────────────────── FUNCIONES AUXILIARES DE FICHEROS ───────────────────── */

static int deleteSingle(const char *name) {
    struct stat st;

    /* lstat, not stat: a symlink must be removed itself, never followed */
    if (lstat(name, &st) == -1) {
        fprintf(stderr, "Imposible borrar %s: %s\n", name, strerror(errno));
        return -1;
    }

    int rc = S_ISDIR(st.st_mode) ? rmdir(name) : unlink(name);

    if (rc == -1) {
        fprintf(stderr, "Imposible borrar %s: %s\n", name, strerror(errno));
        return -1;
    }

    return 0;
}

static int deleteTree(const char *name) {
    struct stat st;

    if (lstat(name, &st) == -1) {
        fprintf(stderr, "deltree: no se puede acceder a '%s': %s\n", name, strerror(errno));
        return -1;
    }

    if (!S_ISDIR(st.st_mode)) {
        if (unlink(name) == -1) {
            fprintf(stderr, "deltree: no se puede borrar '%s': %s\n", name, strerror(errno));
            return -1;
        }
        return 0;
    }

    DIR *d = opendir(name);

    if (d == NULL) {
        fprintf(stderr, "deltree: no se puede abrir '%s': %s\n", name, strerror(errno));
        return -1;
    }

    int status = 0;
    struct dirent *e;
    char path[PATH_MAX];

    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;

        size_t name_len = strlen(name);
        int ret;

        if (name_len > 0 && name[name_len - 1] == '/') {
            ret = snprintf(path, sizeof(path), "%s%s", name, e->d_name);
        } else {
            ret = snprintf(path, sizeof(path), "%s/%s", name, e->d_name);
        }

        if (ret >= (int)sizeof(path)) {
            fprintf(stderr, "deltree: ruta demasiado larga: '%s/%s'\n", name, e->d_name);
            status = -1;
            continue;
        }

        if (deleteTree(path) == -1)
            status = -1;
    }

    closedir(d);

    if (rmdir(name) == -1) {
        fprintf(stderr, "deltree: no se puede borrar '%s': %s\n", name, strerror(errno));
        status = -1;
    }

    return status;
}

static void MostrarDirActual(void) {
    char dir[PATH_MAX];

    if (getcwd(dir, sizeof(dir)) == NULL)
        perror("Imposible obtener directorio");
    else
        printf("%s\n", dir);
}

static char LetraTF(mode_t m) {
    switch (m & S_IFMT) {
    case S_IFSOCK:
        return 's';
    case S_IFLNK:
        return 'l';
    case S_IFREG:
        return '-';
    case S_IFBLK:
        return 'b';
    case S_IFDIR:
        return 'd';
    case S_IFCHR:
        return 'c';
    case S_IFIFO:
        return 'p';
    default:
        return '?';
    }
}

static char *ConvierteModo(mode_t m, char *permisos) {
    strcpy(permisos, "----------");

    permisos[0] = LetraTF(m);
    if (m & S_IRUSR) permisos[1] = 'r';
    if (m & S_IWUSR) permisos[2] = 'w';
    if (m & S_IXUSR) permisos[3] = 'x';
    if (m & S_IRGRP) permisos[4] = 'r';
    if (m & S_IWGRP) permisos[5] = 'w';
    if (m & S_IXGRP) permisos[6] = 'x';
    if (m & S_IROTH) permisos[7] = 'r';
    if (m & S_IWOTH) permisos[8] = 'w';
    if (m & S_IXOTH) permisos[9] = 'x';
    if (m & S_ISUID) permisos[3] = 's';
    if (m & S_ISGID) permisos[6] = 's';
    if (m & S_ISVTX) permisos[9] = 't';

    return permisos;
}

static void PrintFileItem(const char *path, const char *name, bool long_listing, bool show_link, bool use_acc_time) {
    struct stat st;

    if (lstat(path, &st) == -1) {
        fprintf(stderr, "Error al acceder a %s: %s\n", path, strerror(errno));
        return;
    }

    if (!long_listing) {
        printf("%9ld %s", (long)st.st_size, name);
        if (show_link && S_ISLNK(st.st_mode)) {
            char link_target[PATH_MAX];
            ssize_t len = readlink(path, link_target, sizeof(link_target) - 1);
            if (len != -1) {
                link_target[len] = '\0';
                printf(" -> %s", link_target);
            }
        }
        printf("\n");
    } else {
        char permisos[16];
        ConvierteModo(st.st_mode, permisos);

        char user_str[32], group_str[32];
        struct passwd *pw = getpwuid(st.st_uid);
        if (pw != NULL) {
            snprintf(user_str, sizeof(user_str), "%s", pw->pw_name);
        } else {
            snprintf(user_str, sizeof(user_str), "%u", (unsigned int)st.st_uid);
        }

        struct group *gr = getgrgid(st.st_gid);
        if (gr != NULL) {
            snprintf(group_str, sizeof(group_str), "%s", gr->gr_name);
        } else {
            snprintf(group_str, sizeof(group_str), "%u", (unsigned int)st.st_gid);
        }

        time_t t_file = use_acc_time ? st.st_atime : st.st_mtime;
        struct tm *tm_info = localtime(&t_file);
        char timebuf[32];
        strftime(timebuf, sizeof(timebuf), "%Y/%m/%d-%H:%M", tm_info);

        printf("%s %3ld (%8li) %-8s %-8s %8ld %s %s",
               permisos, (long)st.st_nlink, st.st_ino,
               user_str, group_str,
               (long)st.st_size, timebuf, name);

        if (show_link && S_ISLNK(st.st_mode)) {
            char link_target[PATH_MAX];
            ssize_t len = readlink(path, link_target, sizeof(link_target) - 1);
            if (len != -1) {
                link_target[len] = '\0';
                printf(" -> %s", link_target);
            }
        }

        printf("\n");
    }
}

static void ListDirectoryRecursive(const char *dir_path, bool long_listing, bool show_link, bool use_acc_time, bool show_hidden, int recurse_mode) {
    DIR *d = opendir(dir_path);

    if (!d) {
        fprintf(stderr, "Error al abrir %s: %s\n", dir_path, strerror(errno));
        return;
    }

    struct dirent *entry;
    char **names = NULL;
    int count = 0;
    int capacity = 0;

    while ((entry = readdir(d)) != NULL) {
        if (!show_hidden && entry->d_name[0] == '.') {
            continue;
        }
        if (count >= capacity) {
            capacity = (capacity == 0) ? 32 : capacity * 2;
            char **new_names = realloc(names, capacity * sizeof(char *));
            if (!new_names) {
                perror("realloc");
                break;
            }
            names = new_names;
        }
        names[count] = strdup(entry->d_name);
        count++;
    }

    closedir(d);

    // Recursión ANTES de listar el directorio (-recb)
    if (recurse_mode == 2) {
        for (int i = 0; i < count; i++) {
            if (strcmp(names[i], ".") == 0 || strcmp(names[i], "..") == 0)
                continue;
            char subpath[PATH_MAX];
            size_t len = strlen(dir_path);
            if (len > 0 && dir_path[len - 1] == '/') {
                snprintf(subpath, sizeof(subpath), "%s%s", dir_path, names[i]);
            } else {
                snprintf(subpath, sizeof(subpath), "%s/%s", dir_path, names[i]);
            }
            struct stat st;
            if (lstat(subpath, &st) == 0 && S_ISDIR(st.st_mode)) {
                ListDirectoryRecursive(subpath, long_listing, show_link, use_acc_time, show_hidden, recurse_mode);
            }
        }
    }

    // Listar contenido del directorio actual
    printf("%s:\n", dir_path);
    for (int i = 0; i < count; i++) {
        char fullpath[PATH_MAX];
        size_t len = strlen(dir_path);
        if (len > 0 && dir_path[len - 1] == '/') {
            snprintf(fullpath, sizeof(fullpath), "%s%s", dir_path, names[i]);
        } else {
            snprintf(fullpath, sizeof(fullpath), "%s/%s", dir_path, names[i]);
        }
        PrintFileItem(fullpath, names[i], long_listing, show_link, use_acc_time);
    }

    // Recursión DESPUÉS de listar el directorio (-reca)
    if (recurse_mode == 1) {
        for (int i = 0; i < count; i++) {
            if (strcmp(names[i], ".") == 0 || strcmp(names[i], "..") == 0)
                continue;
            char subpath[PATH_MAX];
            size_t len = strlen(dir_path);
            if (len > 0 && dir_path[len - 1] == '/') {
                snprintf(subpath, sizeof(subpath), "%s%s", dir_path, names[i]);
            } else {
                snprintf(subpath, sizeof(subpath), "%s/%s", dir_path, names[i]);
            }
            struct stat st;
            if (lstat(subpath, &st) == 0 && S_ISDIR(st.st_mode)) {
                ListDirectoryRecursive(subpath, long_listing, show_link, use_acc_time, show_hidden, recurse_mode);
            }
        }
    }

    for (int i = 0; i < count; i++) {
        free(names[i]);
    }

    free(names);
}

/* ───────────────────── COMANDOS DEL SHELL ───────────────────── */

void Cmd_date(char *tr) {
    time_t now = time(NULL);
    struct tm *t = localtime(&now);

    if (!tr) {
        char date[11];
        char hour[9];

        strftime(date, sizeof(date), "%d/%m/%Y", t);
        strftime(hour, sizeof(hour), "%H:%M:%S", t);

        printf("%s %s\n", date, hour);
    } else if (!strcmp(tr, "-d")) {
        char date[11];

        strftime(date, sizeof(date), "%d/%m/%Y", t);

        printf("%s\n", date);
    } else if (!strcmp(tr, "-t")) {
        char hour[9];

        strftime(hour, sizeof(hour), "%H:%M:%S", t);

        printf("%s\n", hour);
    } else {
        printf("Uso: date [-d|-t]\n");
    }
}

void Cmd_pid(char *arg) {
    if (arg == NULL)
        printf("El pid del proceso es %d\n", (int)getpid());
    else if (!strcmp(arg, "-p"))
        printf("El pid del proceso padre es %d\n", (int)getppid());
    else
        printf("Uso: pid [-p]\n");
}

void Cmd_autores(char *tr) {
    if (!tr)
        printf("Pablo Bea Dopazo: pablo.bea.dopazo\nSzymon Arthur Zieba Glaz: szymon.zieba\n");
    else if (!strcmp(tr, "-n"))
        printf("Pablo Bea Dopazo\nSzymon Arthur Zieba Glaz\n");
    else if (!strcmp(tr, "-l"))
        printf("pablo.bea.dopazo\nszymon.zieba\n");
    else
        printf("Uso: authors [-n|-l]\n");
}

void Cmd_sysinfo() {
    struct utsname info;

    if (uname(&info) == -1) {
        perror("uname");
        return;
    }

    printf("Sistema operativo: %s\n", info.sysname);
    printf("Nombre de la máquina: %s\n", info.nodename);
    printf("Release/kernel: %s\n", info.release);
    printf("Versión del kernel: %s\n", info.version);
    printf("Arquitectura: %s\n", info.machine);
}

void Cmd_help(char *tr) {
    if (!tr) {
        printf("Available commands:\n"
               "  authors [-l|-n]       date [-d|-t]          pid [-p]              sysinfo\n"
               "  chdir [dir]           help [cmd]            exit                  bye\n"
               "  open [file m1 m2...]  close [df|-f]         listopen              dup df\n"
               "  lseek df pos ref      readstr df cont       writestr df str\n"
               "  makefile name         makedir nam           delete name1...       deltree name1...\n"
               "  listfile [-long][-link][-acc] nam1...       list [-reca][-recb][-hid][-long][-link][-acc] nam1...\n"
               "\n"
               "Memory management:\n"
               "  allocate [-malloc|-shared|-createshared|-mmap] ...\n"
               "  deallocate [-malloc|-shared|-delkey|-mmap|addr] ...\n"
               "  memory [-blocks|-funcs|-vars|-all|-pmap]\n"
               "  i-o [read|write] [-o] f addr cnt\n"
               "  read df addr cont     write df addr cont\n"
               "  recurse n             memfill addr cont hcode\n"
               "  memdump addr cont\n"
               "\n"
               "Process management and environment:\n"
               "  getuid                setuid [-l] id         prio pid [value]\n"
               "  path -add|-del|-clear|-path [dir]\n"
               "  showenv [-environ|-addr]                    showvar name\n"
               "  changevar [-a|-e|-p] var val\n"
               "  fork                  ejec progspec         ejecpri prio progspec\n"
               "  pplano progspec       pplanopri prio progspec\n"
               "  splano progspec       splanopri prio progspec\n"
               "  jobs                  deljobs -term|-sig\n"
               "\n"
               "External programs:\n"
               "  Any command not recognized as a shell command is executed as an external program.\n"
               "  Format: [VAR1] [VAR2] ... executablefile [arg1 arg2 ...]\n");
    } else if (!strcmp(tr, "exit") || !strcmp(tr, "bye") || !strcmp(tr, "quit")) {
        printf("%s: exits the shell\n", tr);
    } else if (!strcmp(tr, "date")) {
        printf("date [-d|-t]: shows current date and/or time (-d date only, -t time only)\n");
    } else if (!strcmp(tr, "pid")) {
        printf("pid [-p]: shows the shell's pid (-p shows parent pid)\n");
    } else if (!strcmp(tr, "authors") || !strcmp(tr, "autores")) {
        printf("authors [-l|-n]: shows authors names and logins (-l logins only, -n names only)\n");
    } else if (!strcmp(tr, "sysinfo") || !strcmp(tr, "infosys")) {
        printf("sysinfo: shows information about the machine\n");
    } else if (!strcmp(tr, "help")) {
        printf("help [cmd]: shows help about commands or a specific command\n");
    } else if (!strcmp(tr, "chdir")) {
        printf("chdir [dir]: changes current working directory to dir, or prints it if no argument\n");
    } else if (!strcmp(tr, "open")) {
        printf("open [file m1 m2...]: opens file with specified modes (cr, ap, ex, ro, rw, wo, tr)\n"
               "                      without arguments lists open files\n");
    } else if (!strcmp(tr, "close")) {
        printf("close df [-f]: closes file descriptor df and eliminates list entry\n");
    } else if (!strcmp(tr, "listopen")) {
        printf("listopen: lists the shell's open files\n");
    } else if (!strcmp(tr, "dup")) {
        printf("dup df: duplicates file descriptor df and adds it to the open files list\n");
    } else if (!strcmp(tr, "lseek")) {
        printf("lseek df pos ref: positions offset (ref: SEEK_SET, SEEK_CUR, SEEK_END)\n");
    } else if (!strcmp(tr, "readstr")) {
        printf("readstr df cont: reads cont bytes from file descriptor df and prints them\n");
    } else if (!strcmp(tr, "writestr")) {
        printf("writestr df str: writes string str to open file descriptor df\n");
    } else if (!strcmp(tr, "makefile")) {
        printf("makefile name: creates an empty file\n");
    } else if (!strcmp(tr, "makedir")) {
        printf("makedir nam: creates a directory\n");
    } else if (!strcmp(tr, "delete")) {
        printf("delete name1 name2...: deletes files, links, or empty directories\n");
    } else if (!strcmp(tr, "deltree")) {
        printf("deltree name1 name2...: deletes files, links, and non-empty directories recursively\n");
    } else if (!strcmp(tr, "listfile")) {
        printf("listfile [-long][-link][-acc] nam1 nam2...: gives info on items (does not list dir contents)\n");
    } else if (!strcmp(tr, "list")) {
        printf("list [-reca][-recb][-hid][-long][-link][-acc] nam1 nam2...: lists directory contents\n");

        // MEMORY MANAGEMENT COMMANDS

    } else if (!strcmp(tr, "allocate")) {
        printf("allocate [-malloc|-shared|-createshared|-mmap] ...: allocates a memory block\n"
               "  Without arguments: lists allocated memory blocks\n"
               "  -malloc siz: allocates siz bytes using malloc\n"
               "  -createshared cl siz: creates and attaches a shared memory block\n"
               "  -shared cl: attaches an existing shared memory block with key cl\n"
               "  -mmap fil perm: maps file fil into memory with permissions perm\n");

    } else if (!strcmp(tr, "deallocate")) {
        printf("deallocate [-malloc|-shared|-delkey|-mmap|addr] ...: deallocates memory blocks\n"
               "  Without arguments: lists allocated memory blocks\n"
               "  -malloc siz: frees a malloc block of the specified size\n"
               "  -shared cl: detaches a shared memory block with key cl\n"
               "  -delkey cl: deletes a shared memory key without detaching it\n"
               "  -mmap fil: unmaps a previously mapped file\n"
               "  addr: deallocates the block located at the specified address\n");

    } else if (!strcmp(tr, "memory")) {
        printf("memory [-blocks|-funcs|-vars|-all|-pmap]: shows information about shell memory\n"
               "  -blocks: lists allocated memory blocks (malloc, shared and mmap)\n"
               "  -funcs: shows addresses of shell and library functions\n"
               "  -vars: shows addresses of automatic, static and external variables\n"
               "  -all: equivalent to -blocks -funcs -vars\n"
               "  -pmap: shows the shell's address space using pmap\n");

    } else if (!strcmp(tr, "i-o")) {
        printf("i-o [read|write] [-o] f addr cnt: transfers data between files and memory\n"
               "  read f addr cnt: reads cnt bytes from file f into memory at addr\n"
               "  write [-o] f addr cnt: writes cnt bytes from memory at addr into file f\n"
               "  -o: allows overwriting the destination file\n");

    } else if (!strcmp(tr, "read")) {
        printf("read df addr cont: reads cont bytes from open file descriptor df into memory at addr\n");

    } else if (!strcmp(tr, "write")) {
        printf("write df addr cont: writes cont bytes from memory address addr to open file descriptor df\n");

    } else if (!strcmp(tr, "recurse")) {
        printf("recurse n: calls a recursive function n times\n"
               "  Each call has an automatic array and a static array of 2048 bytes\n"
               "  Prints their addresses and the parameter before recursing\n");

    } else if (!strcmp(tr, "memfill")) {
        printf("memfill addr cont hcode: fills cont bytes starting at addr with hexadecimal value hcode\n");

    } else if (!strcmp(tr, "memdump")) {
        printf("memdump addr cont: displays cont bytes from memory address addr in hexadecimal and character format\n");

        // PROCESS AND ENVIRONMENT COMMANDS

    } else if (!strcmp(tr, "getuid")) {
        printf("getuid: shows the process's real and effective user IDs and login names\n");

    } else if (!strcmp(tr, "setuid")) {
        printf("setuid [-l] id: changes the process's effective user ID\n"
               "  id: numeric user ID\n"
               "  -l: interprets id as a login name\n");

    } else if (!strcmp(tr, "prio")) {
        printf("prio pid [value]: shows or changes the priority of process pid\n"
               "  pid: process ID\n"
               "  value: new priority (if omitted, shows the current priority)\n");

    } else if (!strcmp(tr, "path")) {
        printf("path -add|-del|-clear|-path [dir]: manipulates the shell's executable search path\n"
               "  -add dir: adds directory dir to the path\n"
               "  -del dir: removes directory dir from the path\n"
               "  -clear: empties the path\n"
               "  -path: adds directories from the environment variable PATH to the path\n");

    } else if (!strcmp(tr, "showenv")) {
        printf("showenv [-environ|-addr]: shows the shell's environment\n"
               "  Without arguments: accesses it through main's third argument\n"
               "  -environ: accesses the environment through the external variable environ\n"
               "  -addr: shows the values and storage addresses of both pointers\n");

    } else if (!strcmp(tr, "showvar")) {
        printf("showvar name: shows the value and addresses of environment variable name\n"
               "  Accesses the variable through main's third argument, environ and getenv\n");

    } else if (!strcmp(tr, "changevar")) {
        printf("changevar [-a|-e|-p] var val: changes the value of environment variable var\n"
               "  -a: accesses the variable through main's third argument\n"
               "  -e: accesses the variable through environ\n"
               "  -p: uses putenv (creates the variable if it does not exist)\n"
               "  With -a and -e, the variable must already exist\n");

    } else if (!strcmp(tr, "fork")) {
        printf("fork: creates a child process and waits for it to finish\n");

    } else if (!strcmp(tr, "ejec")) {
        printf("ejec progspec: executes a program without creating a new process\n"
               "  The current process is replaced by the specified executable\n"
               "  Uses the environment variables listed before the executable\n");

    } else if (!strcmp(tr, "ejecpri")) {
        printf("ejecpri prio progspec: executes a program with the specified priority\n"
               "  Does not create a new process; replaces the current process\n");

    } else if (!strcmp(tr, "pplano")) {
        printf("pplano progspec: creates a foreground process and waits for it to finish\n");

    } else if (!strcmp(tr, "pplanopri")) {
        printf("pplanopri prio progspec: creates a foreground process with the specified priority\n"
               "  The shell waits for the child process to finish\n");

    } else if (!strcmp(tr, "splano")) {
        printf("splano progspec: creates a background process\n"
               "  The process is added to the shell's background process list\n");

    } else if (!strcmp(tr, "splanopri")) {
        printf("splanopri prio progspec: creates a background process with the specified priority\n"
               "  The process is added to the shell's background process list\n");

    } else if (!strcmp(tr, "jobs")) {
        printf("jobs: lists the shell's background processes\n");

    } else if (!strcmp(tr, "deljobs")) {
        printf("deljobs -term|-sig: removes completed background processes from the list\n"
               "  -term: removes processes that terminated normally\n"
               "  -sig: removes processes that terminated due to a signal\n");

    } else {
        printf("help: comando '%s' no encontrado\n", tr);
    }
}


void Cmd_chdir(char *dir) {
    if (dir == NULL)
        MostrarDirActual();
    else if (chdir(dir) == -1)
        perror("Imposible cambiar directorio");
}

void Cmd_open(char *tr[], tList *FicherosAbiertos) {
    if (tr[0] == NULL) {
        Cmd_listopen(FicherosAbiertos);
        return;
    }

    int mode = 0;
    bool acc_set = false;

    for (int i = 1; tr[i] != NULL; i++) {
        if (!strcmp(tr[i], "cr")) mode |= O_CREAT;
        else if (!strcmp(tr[i], "ap")) mode |= O_APPEND;
        else if (!strcmp(tr[i], "ex")) mode |= O_EXCL;
        else if (!strcmp(tr[i], "tr")) mode |= O_TRUNC;
        else if (!strcmp(tr[i], "ro")) {
            mode |= O_RDONLY;
            acc_set = true;
        } else if (!strcmp(tr[i], "wo")) {
            mode |= O_WRONLY;
            acc_set = true;
        } else if (!strcmp(tr[i], "rw")) {
            mode |= O_RDWR;
            acc_set = true;
        } else {
            fprintf(stderr, "open: modo desconocido '%s'\n", tr[i]);
        }
    }

    if (!acc_set) {
        mode |= O_RDWR;
    }

    int df = open(tr[0], mode, 0777);

    if (df == -1) {
        perror("Imposible abrir fichero");
    } else {
        if (AñadirAFicherosAbiertos(df, mode, tr[0], FicherosAbiertos, false)) {
            char modostr[128];
            FormatoModo(mode, modostr, sizeof(modostr));
            printf("Anadida entrada a la tabla ficheros abiertos: descriptor-> %d, modo-> %s, nombre-> %s\n", df, modostr, tr[0]);
        } else {
            printf("No se pudo añadir a la lista\n");
            close(df);
        }
    }
}

void Cmd_close(char *tr[], tList *FicherosAbiertos) {
    if (tr[0] == NULL) {
        printf("Uso: close df [-f]\n");
        return;
    }

    int df;
    bool force = false;
    char *end;
    long value;
    // Procesar argumentos
    if (tr[1] != NULL) {
        if (strcmp(tr[1], "-f")) {
            printf("Uso: close df [-f]\n");
            return;
        }
        force = true;
    }
    // Validar descriptor
    value = strtol(tr[0], &end, 10);
    df = (int)value;
    if (end == tr[0] || *end != '\0' || value < 0 || value > INT_MAX) {
        return;
    }
    // Buscar el descriptor en la lista
    tPosL pos = findItemFunc(&df, *FicherosAbiertos, matchByFd);

    if (pos == LNULL) {
        printf("Descriptor %d no encontrado en la lista de ficheros abiertos\n", df);
        return;
    }
    OpenFile of = getItem(pos, *FicherosAbiertos);
    if (of != NULL) {
        // Comprobar si está asociado a un mapeo activo
        if (of->IsMapped && !force) {
            printf("Descriptor %d corresponde a un mapeo activo. Use -f para cerrarlo\n", df);
            return;
        }
        // Cerrar descriptor
        if (close(df) == -1) {
            perror("Imposible cerrar descriptor");
            return;
        }
        LiberaOpenFile(of);
        deleteAtPosition(pos, FicherosAbiertos);
        printf("Descriptor %d cerrado\n", df);
    }
}

void Cmd_listopen(tList *FicherosAbiertos) {
    if (FicherosAbiertos != NULL) {
        ListarFicherosAbiertos(*FicherosAbiertos);
    }
}

void Cmd_dup(char *tr[], tList *FicherosAbiertos) {
    if (tr[0] == NULL) {
        printf("Uso: dup df\n");
        return;
    }

    int oldfd = atoi(tr[0]);
    int newfd = dup(oldfd);

    if (newfd == -1) {
        perror("Imposible duplicar descriptor");
        return;
    }

    char dup_name[512];
    int mode = fcntl(newfd, F_GETFL);

    if (mode == -1)
        mode = 0;

    bool IsMapped = false;

    tPosL pos = findItemFunc(&oldfd, *FicherosAbiertos, matchByFd);

    if (pos != LNULL) {
        OpenFile oldFile = getItem(pos, *FicherosAbiertos);

        snprintf(dup_name, sizeof(dup_name), "dup %d (%s)",
                 oldfd, oldFile->filename);

        IsMapped = oldFile->IsMapped;
    } else {
        snprintf(dup_name, sizeof(dup_name), "dup %d", oldfd);
    }

    if (!AñadirAFicherosAbiertos(newfd, mode, dup_name, FicherosAbiertos, IsMapped)) {
        close(newfd);
        perror("Error al añadir el descriptor duplicado");
        return;
    }

    printf("Descriptor %d duplicado en %d\n", oldfd, newfd);
}

void Cmd_lseek(char *tr[]) {
    if (tr[0] == NULL || tr[1] == NULL || tr[2] == NULL) {
        printf("Uso: lseek df pos ref\n"
               "ref puede ser SEEK_SET, SEEK_CUR o SEEK_END\n");
        return;
    }

    int df = atoi(tr[0]);
    off_t pos = atoll(tr[1]);
    int whence;

    if (!strcmp(tr[2], "SEEK_SET"))
        whence = SEEK_SET;
    else if (!strcmp(tr[2], "SEEK_CUR"))
        whence = SEEK_CUR;
    else if (!strcmp(tr[2], "SEEK_END"))
        whence = SEEK_END;
    else {
        printf("Referencia no valida: %s (debe ser SEEK_SET, SEEK_CUR o SEEK_END)\n", tr[2]);
        return;
    }

    off_t newpos = lseek(df, pos, whence);

    if (newpos == (off_t)-1) {
        perror("Imposible posicionar puntero");
    } else {
        printf("Nueva posicion del descriptor %d: %lld\n", df, (long long)newpos);
    }
}

void Cmd_readstr(char *tr[]) {
    if (tr[0] == NULL || tr[1] == NULL) {
        printf("Uso: readstr df cont\n");
        return;
    }

    int df = atoi(tr[0]);
    long cont = atol(tr[1]);

    if (cont <= 0) {
        printf("El numero de bytes debe ser mayor que 0\n");
        return;
    }

    char *buffer = malloc(cont + 1);
    if (!buffer) {
        perror("malloc");
        return;
    }

    ssize_t status = read(df, buffer, cont);

    if (status == -1) {
        perror("Imposible leer de descriptor");
    } else {
        buffer[status] = '\0';
        printf("%s\n", buffer);
    }

    free(buffer);
}

void Cmd_writestr(char *tr[]) {
    if (tr[0] == NULL || tr[1] == NULL) {
        printf("Uso: writestr df str\n");
        return;
    }

    int df = atoi(tr[0]);
    size_t total_len = 0;

    for (int i = 1; tr[i] != NULL; i++) {
        total_len += strlen(tr[i]) + 1;
    }

    char *buffer = malloc(total_len + 1);

    if (!buffer) {
        perror("malloc");
        return;
    }

    buffer[0] = '\0';

    for (int i = 1; tr[i] != NULL; i++) {
        strcat(buffer, tr[i]);
        if (tr[i + 1] != NULL) strcat(buffer, " ");
    }

    ssize_t written = write(df, buffer, strlen(buffer));

    if (written == -1) {
        perror("Imposible escribir en descriptor");
    } else {
        printf("%zd bytes escritos en el descriptor %d\n", written, df);
    }

    free(buffer);
}

int Cmd_makefile(char *tr) {
    if (tr == NULL) {
        printf("Uso: makefile name\n");
        return 1;
    }

    int fd = open(tr, O_CREAT | O_WRONLY | O_TRUNC, 0666);

    if (fd == -1) {
        perror("Imposible crear fichero");
        return 1;
    }

    close(fd);
    return 0;
}

int Cmd_makedir(char *tr) {
    if (tr == NULL) {
        printf("Uso: makedir nam\n");
        return 1;
    }

    if (mkdir(tr, 0777) == -1) {
        perror("Imposible crear directorio");
        return 1;
    }

    return 0;
}

void Cmd_delete(char *tr[]) {
    if (tr[0] == NULL) {
        printf("Uso: delete name1 name2 ...\n");
        return;
    }

    for (int i = 0; tr[i] != NULL; i++) {
        deleteSingle(tr[i]);
    }
}

void Cmd_deltree(char *tr[]) {
    if (tr[0] == NULL) {
        printf("Uso: deltree name1 name2 ...\n");
        return;
    }

    for (int i = 0; tr[i] != NULL; i++) {
        deleteTree(tr[i]);
    }
}

void Cmd_listfile(char *tr[]) {
    bool long_listing = false;
    bool show_link = false;
    bool use_acc_time = false;

    int num_files = 0;

    for (int i = 0; tr[i] != NULL; i++) {
        if (!strcmp(tr[i], "-long")) {
            long_listing = true;
        } else if (!strcmp(tr[i], "-link")) {
            show_link = true;
        } else if (!strcmp(tr[i], "-acc")) {
            use_acc_time = true;
        } else {
            num_files++;
        }
    }

    if (num_files == 0) {
        PrintFileItem(".", ".", long_listing, show_link, use_acc_time);
        return;
    }

    for (int i = 0; tr[i] != NULL; i++) {
        if (!strcmp(tr[i], "-long") || !strcmp(tr[i], "-link") || !strcmp(tr[i], "-acc")) {
            continue;
        }
        PrintFileItem(tr[i], tr[i], long_listing, show_link, use_acc_time);
    }
}

void Cmd_list(char *tr[]) {
    bool long_listing = false;
    bool show_link = false;
    bool use_acc_time = false;
    bool show_hidden = false;
    int recurse_mode = 0; // 0: none, 1: reca, 2: recb

    int num_files = 0;

    for (int i = 0; tr[i] != NULL; i++) {
        if (!strcmp(tr[i], "-long")) {
            long_listing = true;
        } else if (!strcmp(tr[i], "-link")) {
            show_link = true;
        } else if (!strcmp(tr[i], "-acc")) {
            use_acc_time = true;
        } else if (!strcmp(tr[i], "-hid")) {
            show_hidden = true;
        } else if (!strcmp(tr[i], "-reca")) {
            recurse_mode = 1;
        } else if (!strcmp(tr[i], "-recb")) {
            recurse_mode = 2;
        } else {
            num_files++;
        }
    }

    if (num_files == 0) {
        ListDirectoryRecursive(".", long_listing, show_link, use_acc_time, show_hidden, recurse_mode);
        return;
    }

    for (int i = 0; tr[i] != NULL; i++) {
        if (!strcmp(tr[i], "-long") || !strcmp(tr[i], "-link") || !strcmp(tr[i], "-acc") ||
            !strcmp(tr[i], "-hid") || !strcmp(tr[i], "-reca") || !strcmp(tr[i], "-recb")) {
            continue;
        }

        struct stat st;

        if (lstat(tr[i], &st) == -1) {
            fprintf(stderr, "Error al acceder a %s: %s\n", tr[i], strerror(errno));
            continue;
        }

        if (S_ISDIR(st.st_mode)) {
            ListDirectoryRecursive(tr[i], long_listing, show_link, use_acc_time, show_hidden, recurse_mode);
        } else {
            PrintFileItem(tr[i], tr[i], long_listing, show_link, use_acc_time);
        }
    }
}
