#include "processCommands.h"
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <pwd.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct SEN {
    const char *nombre;
    int senal;
} SEN;

extern char **environ;

static char **MainEnvironment;
static char ***MainEnvironmentStorage;
static tList OwnedEnvironmentEntries;

static struct SEN sigstrnum[] = {
    {"HUP", SIGHUP},
    {"INT", SIGINT},
    {"QUIT", SIGQUIT},
    {"ILL", SIGILL},
    {"TRAP", SIGTRAP},
    {"ABRT", SIGABRT},
    {"IOT", SIGIOT},
    {"BUS", SIGBUS},
    {"FPE", SIGFPE},
    {"KILL", SIGKILL},
    {"USR1", SIGUSR1},
    {"SEGV", SIGSEGV},
    {"USR2", SIGUSR2},
    {"PIPE", SIGPIPE},
    {"ALRM", SIGALRM},
    {"TERM", SIGTERM},
    {"CHLD", SIGCHLD},
    {"CONT", SIGCONT},
    {"STOP", SIGSTOP},
    {"TSTP", SIGTSTP},
    {"TTIN", SIGTTIN},
    {"TTOU", SIGTTOU},
    {"URG", SIGURG},
    {"XCPU", SIGXCPU},
    {"XFSZ", SIGXFSZ},
    {"VTALRM", SIGVTALRM},
    {"PROF", SIGPROF},
    {"WINCH", SIGWINCH},
    {"IO", SIGIO},
    {"SYS", SIGSYS},
/*senales que no hay en todas partes*/
#ifdef SIGPOLL
    {"POLL", SIGPOLL},
#endif
#ifdef SIGPWR
    {"PWR", SIGPWR},
#endif
#ifdef SIGEMT
    {"EMT", SIGEMT},
#endif
#ifdef SIGINFO
    {"INFO", SIGINFO},
#endif
#ifdef SIGSTKFLT
    {"STKFLT", SIGSTKFLT},
#endif
#ifdef SIGCLD
    {"CLD", SIGCLD},
#endif
#ifdef SIGLOST
    {"LOST", SIGLOST},
#endif
#ifdef SIGCANCEL
    {"CANCEL", SIGCANCEL},
#endif
#ifdef SIGTHAW
    {"THAW", SIGTHAW},
#endif
#ifdef SIGFREEZE
    {"FREEZE", SIGFREEZE},
#endif
#ifdef SIGLWP
    {"LWP", SIGLWP},
#endif
#ifdef SIGWAITING
    {"WAITING", SIGWAITING},
#endif
    {NULL, -1},
};

/* Adaptada de P3/HelpCodes/helpCode.c. */
static const char *NombreSenal(int sen) {
    int i;
    for (i = 0; sigstrnum[i].nombre != NULL; i++)
        if (sen == sigstrnum[i].senal)
            return sigstrnum[i].nombre;
    return "SIGUNKNOWN";
}

static void FreeBackgroundProcess(void *item) {
    process *p = item;

    for (int i = 0; p->commandLine[i] != NULL; i++)
        free(p->commandLine[i]);
    free(p->commandLine);
    free(p);
}

void CleanupBackgroundProcesses(tList *backgroundProcesses) {
    deleteListWithData(backgroundProcesses, FreeBackgroundProcess);
}

static void UpdateJobStatus(process *p) {
    int status;
    pid_t result;

    /* waitpid solo notifica una vez la terminación de cada hijo. */
    if (p->status == FINISHED || p->status == SIGNALED)
        return;

    do {
        result = waitpid(p->pid, &status, WNOHANG | WUNTRACED | WCONTINUED);
    } while (result == -1 && errno == EINTR);

    if (result == -1)
        perror("waitpid");
    if (result != p->pid)
        return;

    if (WIFEXITED(status)) {
        p->status = FINISHED;
        p->statusValue = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        p->status = SIGNALED;
        p->statusValue = WTERMSIG(status);
    } else if (WIFSTOPPED(status)) {
        p->status = STOPPED;
        p->statusValue = WSTOPSIG(status);
    } else if (WIFCONTINUED(status)) {
        p->status = ACTIVE;
        p->statusValue = 0;
    }
}

static void PrintJob(const process *p) {
    static const char *const states[] = {
        [FINISHED] = "TERMINADO",
        [STOPPED] = "PARADO",
        [SIGNALED] = "SENALADO",
        [ACTIVE] = "ACTIVO",
    };
    struct passwd *account = getpwuid(p->uid);
    char numericUser[32];
    const char *user;
    struct tm *launchTime = localtime(&p->date);
    char date[32] = "?";
    int priority = -1;

    if (account != NULL) {
        user = account->pw_name;
    } else {
        snprintf(numericUser, sizeof(numericUser), "%ju", (uintmax_t)p->uid);
        user = numericUser;
    }
    if (launchTime != NULL)
        strftime(date, sizeof(date), "%Y/%m/%d %H:%M:%S", launchTime);
    if (p->status == ACTIVE || p->status == STOPPED)
        priority = getpriority(PRIO_PROCESS, p->pid);

    printf("%6d %11s p=%d %s %s", p->pid, user, priority, date, states[p->status]);
    if (p->status == STOPPED || p->status == SIGNALED)
        printf(" (%s)", NombreSenal(p->statusValue));
    else
        printf(" (%03d)", p->statusValue);
    for (int i = 0; p->commandLine[i] != NULL; i++)
        printf(" %s", p->commandLine[i]);
    putchar('\n');
}

static char **FindEnvironmentEntry(char **environment, const char *name) {
    size_t nameLength = strlen(name);
    int i;

    if (environment == NULL)
        return NULL;
    for (i = 0; environment[i] != NULL; i++) {
        if (strncmp(environment[i], name, nameLength) == 0 &&
            environment[i][nameLength] == '=')
            return &environment[i];
    }
    return NULL;
}

static void ReleaseEnvironmentEntry(char *entry) {
    tPosL position = findItem(entry, OwnedEnvironmentEntries);
    if (position == LNULL)
        return;

    /* Los dos vectores pueden seguir apuntando a la misma cadena. */
    char **environments[] = {MainEnvironment, environ};
    for (size_t i = 0; i < sizeof(environments) / sizeof(environments[0]); i++) {
        for (char **slot = environments[i]; slot != NULL && *slot != NULL; slot++)
            if (*slot == entry)
                return;
    }

    deleteAtPosition(position, &OwnedEnvironmentEntries);
    free(entry);
}

void CleanupEnvironmentEntries(void) {
    deleteListWithData(&OwnedEnvironmentEntries, free);
}

static char *CreateEnvironmentEntry(const char *name, const char *value) {
    size_t nameLength = strlen(name);
    size_t valueLength = strlen(value);
    size_t entrySize;
    char *entry;
    int written;

    if (valueLength > SIZE_MAX - 2 ||
        nameLength > SIZE_MAX - valueLength - 2) {
        errno = ENOMEM;
        return NULL;
    }
    entrySize = nameLength + valueLength + 2;
    entry = malloc(entrySize);
    if (entry == NULL)
        return NULL;
    written = snprintf(entry, entrySize, "%s=%s", name, value);
    if (written < 0 || (size_t)written >= entrySize) {
        free(entry);
        errno = EINVAL;
        return NULL;
    }
    if (!insertItem(entry, LNULL, &OwnedEnvironmentEntries)) {
        free(entry);
        errno = ENOMEM;
        return NULL;
    }
    return entry;
}

static int ChangeEnvironmentEntry(char **environment, const char *name,
                                  const char *value) {
    char **entry = FindEnvironmentEntry(environment, name);
    char *replacement;

    if (entry == NULL) {
        errno = ENOENT;
        return -1;
    }
    replacement = CreateEnvironmentEntry(name, value);
    if (replacement == NULL)
        return -1;
    char *previous = *entry;
    *entry = replacement;
    ReleaseEnvironmentEntry(previous);
    return 0;
}

void SetMainEnvironment(char **environment, char ***environmentStorage) {
    MainEnvironment = environment;
    MainEnvironmentStorage = environmentStorage;
}

static void PrintEnvironment(char **environment, const char *source) {
    int i;
    if (environment == NULL)
        return;
    for (i = 0; environment[i] != NULL; i++)
        printf("%p->%s[%d]=(%p) %s\n", (void *)&environment[i], source, i,
               (void *)environment[i], environment[i]);
}

static tList SearchPath;

static int ComparePathDirectory(const void *left, const void *right) {
    return strcmp((const char *)left, (const char *)right) == 0;
}

/* Adaptada de P3/HelpCodes/Shell/Version-4/path.c. */
static int PathAdd(char *directory) {
    char *copy;

    copy = strdup(directory);
    if (copy == NULL)
        return -1;
    if (!insertItem(copy, LNULL, &SearchPath)) {
        free(copy);
        return -1;
    }
    return 0;
}

/* Adaptada de P3/HelpCodes/Shell/Version-4/path.c. */
static void PathClear(void) {
    deleteListWithData(&SearchPath, free);
}

/* Adaptada de P3/HelpCodes/Shell/Version-4/path.c. */
static void PathDel(char *directory) {
    tPosL position = findItemFunc(directory, SearchPath, ComparePathDirectory);
    if (position == LNULL)
        return;
    free(getItem(position, SearchPath));
    deleteAtPosition(position, &SearchPath);
}

/* Adaptada de P3/HelpCodes/Shell/Version-4/path.c. */
static void PathPrint(void) {
    tPosL position;
    for (position = first(SearchPath); position != LNULL;
         position = next(position, SearchPath))
        printf("%s\n", (char *)getItem(position, SearchPath));
}

/* Adaptada de P3/HelpCodes/Shell/Version-4/path.c. */
static int PathAddPath(void) {
    char *environmentPath = getenv("PATH");
    char *directory;
    char copy[2048];
    int imported = 0;

    if (environmentPath == NULL)
        return 0;
    /* La referencia importa como máximo los primeros 2047 bytes del PATH. */
    snprintf(copy, sizeof(copy), "%s", environmentPath);
    for (directory = strtok(copy, ":"); directory != NULL;
         directory = strtok(NULL, ":")) {
        if (PathAdd(directory) == -1)
            return -1;
        imported++;
    }
    return imported;
}

void CleanupSearchPath(void) {
    PathClear();
}

/* Adaptada de P3/HelpCodes/Shell/Version-4/path.c (Ejecutable). */
static char *ResolveExecutable(const char *program) {

    if (program == NULL || program[0] == '\0') {
        errno = ENOENT;
        return NULL;
    }

    /* Si contiene '/', se trata como una ruta explícita */
    if (strchr(program, '/') != NULL) {
        if (access(program, X_OK) == 0)
            return strdup(program);

        return NULL;
    }

    /* Buscamos el ejecutable en SearchPath */
    for (tPosL position = first(SearchPath); position != LNULL;
         position = next(position, SearchPath)) {

        const char *directory = getItem(position, SearchPath);
        size_t length = strlen(directory) + strlen(program) + 2;

        char *candidate = malloc(length);

        if (candidate == NULL)
            return NULL;

        snprintf(candidate, length, "%s/%s", directory, program);

        if (access(candidate, X_OK) == 0)
            return candidate;

        free(candidate);
    }

    errno = ENOENT;
    return NULL;
}

void Cmd_getuid() {
    uid_t uid = getuid();
    struct passwd *usuario = getpwuid(uid);
    printf("Credencial real: %ju, (%s)\n", (uintmax_t)uid, usuario ? usuario->pw_name : "Desconocido");
    uid_t euid = geteuid();
    usuario = getpwuid(euid);
    printf("Credencial efectiva: %ju, (%s)\n", (uintmax_t)euid, usuario ? usuario->pw_name : "Desconocido");
}

void Cmd_setuid(char *tr[]) {
    if (tr[0] == NULL || (strcmp(tr[0], "-l") == 0 && tr[1] == NULL)) {
        Cmd_getuid();
        return;
    }

    uid_t uid;
    if (strcmp(tr[0], "-l") == 0) {
        errno = 0;
        struct passwd *usuario = getpwnam(tr[1]);
        if (usuario == NULL) {
            if (errno != 0)
                perror("Imposible buscar usuario");
            else
                fprintf(stderr, "Usuario no existente %s\n", tr[1]);
            return;
        }
        uid = usuario->pw_uid;
    } else {
        char *end;
        errno = 0;
        uintmax_t value = strtoumax(tr[0], &end, 10);
        if (tr[0][0] == '-' || end == tr[0] || *end != '\0' ||
            errno == ERANGE || value >= (uintmax_t)((uid_t)-1)) {
            fprintf(stderr, "Valor no valido de la credencial %s\n", tr[0]);
            return;
        }
        uid = (uid_t)value;
    }

    if (seteuid(uid) == -1)
        perror("Imposible cambiar credencial");
}

void Cmd_prio(char *tr[]) {
    pid_t pid = getpid();
    if (tr[0] != NULL) {
        char *end;
        errno = 0;
        long value = strtol(tr[0], &end, 10);
        if (end == tr[0] || *end != '\0' || errno == ERANGE ||
            value < 0 || value > INT_MAX) {
            fprintf(stderr, "PID no valido: %s\n", tr[0]);
            return;
        }
        pid = (pid_t)value;
    }

    if (tr[0] == NULL || tr[1] == NULL) {
        errno = 0;
        int prio = getpriority(PRIO_PROCESS, pid);
        if (prio == -1 && errno != 0) {
            fprintf(stderr, "Imposible obtener prioridad de proceso %d: %s\n",
                    pid, strerror(errno));
            return;
        }
        printf("Prioridad del proceso %d es %d\n", pid, prio);
    } else {
        char *end;
        errno = 0;
        long value = strtol(tr[1], &end, 10);
        if (end == tr[1] || *end != '\0' || errno == ERANGE ||
            value < INT_MIN || value > INT_MAX) {
            fprintf(stderr, "Prioridad no valida: %s\n", tr[1]);
            return;
        }
        if (setpriority(PRIO_PROCESS, pid, (int)value) == -1)
            fprintf(stderr, "imposible cambiar la prioridad del proceso  %d:%s\n",
                    pid, strerror(errno));
    }
}

void Cmd_path(char *tr[]) {
    if (tr[0] == NULL) {
        PathPrint();
    } else if (strcmp(tr[0], "-add") == 0) {
        if (tr[1] == NULL) {
            errno = EFAULT;
            perror("Imposible realizar operacion -add");
        } else if (PathAdd(tr[1]) == -1) {
            perror("Imposible realizar operacion -add");
        }
    } else if (strcmp(tr[0], "-del") == 0) {
        if (tr[1] == NULL) {
            errno = ENOENT;
            perror("Imposible realizar operacion -del");
        } else {
            PathDel(tr[1]);
        }
    } else if (strcmp(tr[0], "-clear") == 0) {
        PathClear();
    } else if (strcmp(tr[0], "-path") == 0) {
        int imported = PathAddPath();
        if (imported == -1)
            perror("Imposible realizar operacion -path");
        else
            printf("Importados %d directorios en la ruta de busqueda\n", imported);
    } else if (strcmp(tr[0], "-?") == 0 || strcmp(tr[0], "-help") == 0) {
        printf("path: [-add|-del|-clear|-path]..\tManipula o muestra la ruta de busqueda del shell (path)\n"
               "\t-add dir: aniade dir a la ruta de busqueda(equiv +dir)\n"
               "\t-del dir: elimina dir de la ruta de busqueda (equiv -dir)\n"
               "\t-clear: vacia la ruta de busqueda\n"
               "\t-path: importa el PATH en la ruta de busqueda\n");
    } else if (tr[0][0] == '+' && tr[0][1] != '\0') {
        if (PathAdd(tr[0] + 1) == -1)
            perror("Imposible realizar operacion -add");
    } else if (tr[0][0] == '-' && tr[0][1] != '\0') {
        PathDel(tr[0] + 1);
    }
}

void Cmd_showenv(char *tr[]) {
    if (tr[0] == NULL) {
        PrintEnvironment(MainEnvironment, "main arg3");
    } else if (strcmp(tr[0], "-environ") == 0) {
        PrintEnvironment(environ, "environ");
    } else if (strcmp(tr[0], "-addr") == 0) {
        printf("environ:   %p (almacenado en %p)\n",
               (void *)environ, (void *)&environ);
        printf("main arg3: %p (almacenado en %p)\n",
               (void *)MainEnvironment, (void *)MainEnvironmentStorage);
    } else if (strcmp(tr[0], "-?") == 0 || strcmp(tr[0], "-help") == 0) {
        printf("showenv: [-environ|-addr] \t Muestra el entorno del proceso\n"
               "\t-environ: accede usando environ (en lugar del tercer arg de main)\n"
               "\t-addr: muestra el valor y donde se almacenan environ y el 3er arg main \n");
    } else {
        fprintf(stderr, "Uso: showenv [-environ|-addr]\n");
    }
}

void Cmd_showvar(char *tr[]) {
    char **entry;
    char *value;

    if (tr[0] == NULL) {
        PrintEnvironment(MainEnvironment, "main arg3");
        return;
    }
    
    if (strcmp(tr[0], "-?") == 0 || strcmp(tr[0], "-help") == 0) {
        printf("showvar: var\tMuestra el valor y las direcciones de la variable de entorno var\n");
        return;
    }

    entry = FindEnvironmentEntry(MainEnvironment, tr[0]);
    if (entry != NULL)
        printf("Con arg3 main %s(%p) @%p\n",
               *entry, (void *)*entry, (void *)entry);

    entry = FindEnvironmentEntry(environ, tr[0]);
    if (entry != NULL)
        printf("  Con environ %s(%p) @%p\n",
               *entry, (void *)*entry, (void *)entry);

    value = getenv(tr[0]);
    if (value != NULL)
        printf("   Con getenv %s(%p)\n", value, (void *)value);
}

void Cmd_changevar(char *tr[]) {
    char *entry;

    if (tr[0] != NULL && (strcmp(tr[0], "-?") == 0 || strcmp(tr[0], "-help") == 0)) {
        printf("changevar: [-a|-e|-p] var valor\tCambia el valor de una variable de entorno\n"
               "\t-a: accede por el tercer arg de main\n"
               "\t-e: accede mediante environ\n"
               "\t-p: accede mediante putenv\n");
        return;
    }
    if (tr[0] == NULL || tr[1] == NULL || tr[2] == NULL) {
        fprintf(stderr, "Uso: changevar [-a|-e|-p] var valor\n");
        return;
    }

    if (strcmp(tr[0], "-a") == 0) {
        if (ChangeEnvironmentEntry(MainEnvironment, tr[1], tr[2]) == -1)
            perror("Imposible cambiar variable");
    } else if (strcmp(tr[0], "-e") == 0) {
        if (ChangeEnvironmentEntry(environ, tr[1], tr[2]) == -1)
            perror("Imposible cambiar variable");
    } else if (strcmp(tr[0], "-p") == 0) {
        entry = CreateEnvironmentEntry(tr[1], tr[2]);
        if (entry == NULL) {
            perror("Imposible cambiar variable");
            return;
        }
        /* putenv toma el nombre hasta el primer '=' de la cadena. */
        char *separator = strchr(entry, '=');
        *separator = '\0';
        char **previousEntry = FindEnvironmentEntry(environ, entry);
        char *previous = previousEntry != NULL ? *previousEntry : NULL;
        *separator = '=';
        if (putenv(entry) == -1) {
            perror("Imposible cambiar variable");
            ReleaseEnvironmentEntry(entry);
        } else {
            ReleaseEnvironmentEntry(previous);
        }
    } else {
        fprintf(stderr, "Uso: changevar [-a|-e|-p] var valor\n");
    }
}

/* Adaptada de P3/HelpCodes/helpCode.c. */
void Cmd_fork(char *tr[], tList *backgroundProcesses) {
    pid_t pid;

    if (tr[0] != NULL && (strcmp(tr[0], "-?") == 0 || strcmp(tr[0], "-help") == 0)) {
        printf("fork: \tEl shell hace fork y queda en espera a que su hijo termine\n");
        return;
    }

    fflush(stdout);
    pid = fork();

    if (pid < 0) {
        perror("fork");
        return;
    }

    if (pid == 0) {
        CleanupBackgroundProcesses(backgroundProcesses);
        printf("ejecutando proceso %d\n", getpid());
        return;
    }

    while (waitpid(pid, NULL, 0) == -1) {
        if (errno != EINTR) {
            perror("waitpid");
            break;
        }
    }
}

void Cmd_ejec(char *tr[]) {
    if (tr[0] != NULL && (strcmp(tr[0], "-?") == 0 || strcmp(tr[0], "-help") == 0)) {
        printf("ejec: [VAR1 VAR2 ...] prog [args ...]\tEjecuta, sin crear proceso, prog con argumentos\n"
               "\t en un entorno que contiene solo las variables indicadas\n");
        return;
    }

    size_t variables = 0;
    while (tr[variables] != NULL && FindEnvironmentEntry(environ, tr[variables]) != NULL)
        variables++;

    char **arguments = tr + variables;
    if (arguments[0] == NULL) {
        errno = EFAULT;
        perror("Imposible ejecutar");
        return;
    }

    char **selected = NULL;
    if (variables != 0) {
        selected = malloc((variables + 1) * sizeof(*selected));
        if (selected == NULL) {
            perror("Imposible ejecutar");
            return;
        }
        for (size_t i = 0; i < variables; i++)
            selected[i] = *FindEnvironmentEntry(environ, tr[i]);
        selected[variables] = NULL;
    }

    char *program = ResolveExecutable(arguments[0]);
    if (program != NULL) {
        fflush(stdout);
        execve(program, arguments, selected != NULL ? selected : environ);
    }

    perror("Imposible ejecutar");
    free(program);
    free(selected);
}

void Cmd_ejecpri(char *tr[]) {
    if (tr[0] == NULL)
        return;
    if (strcmp(tr[0], "-?") == 0 || strcmp(tr[0], "-help") == 0) {
        printf("ejecpri: prio prog args....\tEjecuta, sin crear proceso, prog con argumentos con la prioridad cambiada a prio\n");
        return;
    }

    char *end;
    errno = 0;
    long prio = strtol(tr[0], &end, 10);
    if (end == tr[0] || *end != '\0' || errno == ERANGE ||
        prio < INT_MIN || prio > INT_MAX) {
        fprintf(stderr, "Prioridad no válida: %s\n", tr[0]);
        return;
    }
    if (tr[1] == NULL) {
        errno = EFAULT;
        perror("Imposible ejecutar");
        return;
    }

    if (setpriority(PRIO_PROCESS, getpid(), (int)prio) == -1) {
        int error = errno;
        perror("Imposible cambiar prioridad");
        errno = error;
        perror("Imposible ejecutar");
        return;
    }

    char **arguments = tr + 1;
    size_t variables = 0;
    while (arguments[variables] != NULL && FindEnvironmentEntry(environ, arguments[variables]) != NULL)
        variables++;

    if (arguments[variables] == NULL) {
        errno = EFAULT;
        perror("Imposible ejecutar");
        return;
    }

    char **selected = NULL;
    if (variables != 0) {
        selected = malloc((variables + 1) * sizeof(*selected));
        if (selected == NULL) {
            perror("Imposible ejecutar");
            return;
        }
        for (size_t i = 0; i < variables; i++)
            selected[i] = *FindEnvironmentEntry(environ, arguments[i]);
        selected[variables] = NULL;
    }

    arguments += variables;
    char *program = ResolveExecutable(arguments[0]);
    if (program != NULL) {
        fflush(stdout);
        execve(program, arguments, selected != NULL ? selected : environ);
    }

    perror("Imposible ejecutar");
    free(program);
    free(selected);
}

void Cmd_pplano(char *tr[]) {
    if (tr[0] == NULL) {
        errno = EFAULT;
        perror("No ejecutado");
        return;
    }
    if (strcmp(tr[0], "-?") == 0 || strcmp(tr[0], "-help") == 0) {
        printf("pplano: prog args...\tCrea un proceso que ejecuta en primer plano prog con argumentos\n");
        return;
    }

    fflush(stdout);
    pid_t pid = fork();

    if (pid == -1) {
        perror("Imposible crear proceso");
        return;
    }

    if (pid == 0) {
        size_t variables = 0;
        while (tr[variables] != NULL && FindEnvironmentEntry(environ, tr[variables]) != NULL)
            variables++;

        char **arguments = tr + variables;
        if (arguments[0] == NULL) {
            errno = EFAULT;
            perror("No ejecutado");
            _exit(255);
        }

        char **selected = NULL;
        if (variables != 0) {
            selected = malloc((variables + 1) * sizeof(*selected));
            if (selected == NULL) {
                perror("No ejecutado");
                _exit(255);
            }
            for (size_t i = 0; i < variables; i++)
                selected[i] = *FindEnvironmentEntry(environ, tr[i]);
            selected[variables] = NULL;
        }

        char *program = ResolveExecutable(arguments[0]);
        if (program != NULL)
            execve(program, arguments, selected != NULL ? selected : environ);

        perror("No ejecutado");
        free(program);
        free(selected);
        _exit(255);
    } else {
        // Proceso padre: espera a que termine el hijo
        while (waitpid(pid, NULL, 0) == -1) {
            if (errno != EINTR) {
                perror("waitpid");
                return;
            }
        }
    }
}

void Cmd_pplanopri(char *tr[]) {
    if (tr[0] == NULL)
        return;
    if (strcmp(tr[0], "-?") == 0 || strcmp(tr[0], "-help") == 0) {
        printf("pplanopri: prio prog args...\tCrea un proceso que ejecuta en primer plano prog con argumentos  con la prioridad cambiada a prio\n");
        return;
    }

    char *end;
    errno = 0;
    long prio = strtol(tr[0], &end, 10);
    if (end == tr[0] || *end != '\0' || errno == ERANGE ||
        prio < INT_MIN || prio > INT_MAX) {
        fprintf(stderr, "Prioridad no válida: %s\n", tr[0]);
        return;
    }
    if (tr[1] == NULL) {
        errno = EFAULT;
        perror("No ejecutado");
        return;
    }

    fflush(stdout);
    pid_t pid = fork();

    if (pid == -1) {
        perror("Imposible crear proceso");
        return;
    }

    if (pid == 0) {
        if (setpriority(PRIO_PROCESS, getpid(), (int)prio) == -1) {
            int error = errno;
            perror("Imposible cambiar prioridad");
            errno = error;
            perror("No ejecutado");
            _exit(255);
        }

        char **arguments = tr + 1;
        size_t variables = 0;
        while (arguments[variables] != NULL && FindEnvironmentEntry(environ, arguments[variables]) != NULL)
            variables++;

        if (arguments[variables] == NULL) {
            errno = EFAULT;
            perror("No ejecutado");
            _exit(255);
        }

        char **selected = NULL;
        if (variables != 0) {
            selected = malloc((variables + 1) * sizeof(*selected));
            if (selected == NULL) {
                perror("No ejecutado");
                _exit(255);
            }
            for (size_t i = 0; i < variables; i++)
                selected[i] = *FindEnvironmentEntry(environ, arguments[i]);
            selected[variables] = NULL;
        }

        arguments += variables;
        char *program = ResolveExecutable(arguments[0]);
        if (program != NULL)
            execve(program, arguments, selected != NULL ? selected : environ);

        perror("No ejecutado");
        free(program);
        free(selected);
        _exit(255);
    } else {
        while (waitpid(pid, NULL, 0) == -1) {
            if (errno != EINTR) {
                perror("waitpid");
                return;
            }
        }
    }
}

char **CopyCommandLine(char *tr[]) {
    int n = 0;

    while (tr[n] != NULL)
        n++;

    char **copy = malloc((n + 1) * sizeof(char *));

    if (copy == NULL)
        return NULL;

    for (int i = 0; i < n; i++) {
        copy[i] = strdup(tr[i]);

        if (copy[i] == NULL) {
            for (int j = 0; j < i; j++)
                free(copy[j]);

            free(copy);
            return NULL;
        }
    }

    copy[n] = NULL;
    return copy;
}

void Cmd_splano(char *tr[], tList *BackgroundProcesses) {
    if (tr[0] == NULL) {
        errno = EFAULT;
        perror("No ejecutado");
        return;
    }
    if (strcmp(tr[0], "-?") == 0 || strcmp(tr[0], "-help") == 0) {
        printf("splano: prog args...\tCrea un proceso que ejecuta en segundo plano prog con argumentos\n");
        return;
    }

    // Preparamos la información del proceso
    process *p = malloc(sizeof(process));

    if (p == NULL) {
        perror("Error reservando memoria");
        return;
    }

    p->commandLine = CopyCommandLine(tr);

    if (p->commandLine == NULL) {
        free(p);
        perror("Error copiando la linea de comandos");
        return;
    }

    if (!insertItem(p, LNULL, BackgroundProcesses)) {
        perror("Error registrando el proceso");
        FreeBackgroundProcess(p);
        return;
    }

    fflush(stdout);
    pid_t pid = fork();

    if (pid == -1) {
        perror("Imposible crear proceso");

        deleteAtPosition(last(*BackgroundProcesses), BackgroundProcesses);
        FreeBackgroundProcess(p);
        return;
    }

    if (pid == 0) {
        size_t variables = 0;
        while (tr[variables] != NULL && FindEnvironmentEntry(environ, tr[variables]) != NULL)
            variables++;

        char **arguments = tr + variables;
        if (arguments[0] == NULL) {
            errno = EFAULT;
            perror("No ejecutado");
            _exit(255);
        }

        char **selected = NULL;
        if (variables != 0) {
            selected = malloc((variables + 1) * sizeof(*selected));
            if (selected == NULL) {
                perror("No ejecutado");
                _exit(255);
            }
            for (size_t i = 0; i < variables; i++)
                selected[i] = *FindEnvironmentEntry(environ, tr[i]);
            selected[variables] = NULL;
        }

        char *program = ResolveExecutable(arguments[0]);
        if (program != NULL)
            execve(program, arguments, selected != NULL ? selected : environ);

        perror("No ejecutado");
        free(program);
        free(selected);
        _exit(255);
    } else {
        p->pid = pid;
        p->uid = geteuid();
        p->date = time(NULL);
        p->status = ACTIVE;
        p->statusValue = 0;
    }
}

void Cmd_splanopri(char *tr[], tList *BackgroundProcesses) {
    if (tr[0] == NULL)
        return;
    if (strcmp(tr[0], "-?") == 0 || strcmp(tr[0], "-help") == 0) {
        printf("splanopri: prio prog args...\tCrea un proceso que ejecuta en segundo plano prog con argumentos con la prioridad cambiada a prio\n");
        return;
    }

    char *end;
    errno = 0;
    long prio = strtol(tr[0], &end, 10);
    if (end == tr[0] || *end != '\0' || errno == ERANGE ||
        prio < INT_MIN || prio > INT_MAX) {
        fprintf(stderr, "Prioridad no válida: %s\n", tr[0]);
        return;
    }
    if (tr[1] == NULL) {
        errno = EFAULT;
        perror("No ejecutado");
        return;
    }

    process *p = malloc(sizeof(process));

    if (p == NULL) {
        perror("Error reservando memoria");
        return;
    }

    p->commandLine = CopyCommandLine(&tr[1]);

    if (p->commandLine == NULL) {
        free(p);
        perror("Error copiando la linea de comandos");
        return;
    }

    if (!insertItem(p, LNULL, BackgroundProcesses)) {
        perror("Error registrando el proceso");
        FreeBackgroundProcess(p);
        return;
    }

    fflush(stdout);
    pid_t pid = fork();

    if (pid == -1) {
        perror("Imposible crear proceso");

        deleteAtPosition(last(*BackgroundProcesses), BackgroundProcesses);
        FreeBackgroundProcess(p);
        return;
    }

    if (pid == 0) {
        if (setpriority(PRIO_PROCESS, getpid(), (int)prio) == -1) {
            int error = errno;
            perror("Imposible cambiar prioridad");
            errno = error;
            perror("No ejecutado");
            _exit(255);
        }

        char **arguments = tr + 1;
        size_t variables = 0;
        while (arguments[variables] != NULL && FindEnvironmentEntry(environ, arguments[variables]) != NULL)
            variables++;

        if (arguments[variables] == NULL) {
            errno = EFAULT;
            perror("No ejecutado");
            _exit(255);
        }

        char **selected = NULL;
        if (variables != 0) {
            selected = malloc((variables + 1) * sizeof(*selected));
            if (selected == NULL) {
                perror("No ejecutado");
                _exit(255);
            }
            for (size_t i = 0; i < variables; i++)
                selected[i] = *FindEnvironmentEntry(environ, arguments[i]);
            selected[variables] = NULL;
        }

        arguments += variables;
        char *program = ResolveExecutable(arguments[0]);
        if (program != NULL)
            execve(program, arguments, selected != NULL ? selected : environ);

        perror("No ejecutado");
        free(program);
        free(selected);
        _exit(255);
    } else {
        p->pid = pid;
        p->uid = geteuid();
        p->date = time(NULL);
        p->status = ACTIVE;
        p->statusValue = 0;
    }
}

void Cmd_jobs(char *tr[], tList backgroundProcesses) {
    if (tr[0] != NULL && (strcmp(tr[0], "-?") == 0 || strcmp(tr[0], "-help") == 0)) {
        printf("jobs: \tLista los procesos en segundo plano\n");
        return;
    }

    for (tPosL position = first(backgroundProcesses); position != LNULL;
         position = next(position, backgroundProcesses)) {
        process *p = getItem(position, backgroundProcesses);
        UpdateJobStatus(p);
        PrintJob(p);
    }
}

void Cmd_deljobs(char *tr[], tList *backgroundProcesses) {
    if (tr[0] != NULL && (strcmp(tr[0], "-?") == 0 || strcmp(tr[0], "-help") == 0)) {
        printf("deljobs: [-term|-sig]\tElimina procesos de la lista de jobs\n"
               "\t-term: elimina los procesos terminados normalmente\n"
               "\t-sig: elimina los procesos terminados por senal\n");
        return;
    }

    if (tr[0] != NULL) {
        if (tr[1] != NULL ||
            (strcmp(tr[0], "-term") != 0 && strcmp(tr[0], "-sig") != 0)) {
            printf("Uso: deljobs [-term|-sig]\n");
            return;
        }

        enum processType targetStatus =
            strcmp(tr[0], "-term") == 0 ? FINISHED : SIGNALED;

        tPosL position = first(*backgroundProcesses);

        while (position != LNULL) {
            tPosL nextPosition = next(position, *backgroundProcesses);
            process *p = getItem(position, *backgroundProcesses);

            /* Actualizamos el estado antes de comprobar si hay que eliminarlo. */
            UpdateJobStatus(p);

            if (p->status == targetStatus) {
                deleteAtPosition(position, backgroundProcesses);
                FreeBackgroundProcess(p);
            }

            position = nextPosition;
        }
    }

    /* Mostramos los procesos restantes y actualizamos sus estados. */
    char *jobsArguments[] = {NULL};
    Cmd_jobs(jobsArguments, *backgroundProcesses);
}

void Cmd_externo(char *tr[]) {
    fflush(stdout);
    pid_t pid = fork();

    if (pid == -1) {
        perror("Imposible crear proceso");
        return;
    }
    if (pid == 0) {
        size_t variables = 0;
        while (tr[variables] != NULL && FindEnvironmentEntry(environ, tr[variables]) != NULL)
            variables++;

        char **arguments = tr + variables;
        if (arguments[0] == NULL) {
            errno = EFAULT;
            perror("No ejecutado");
            _exit(255);
        }

        char **selected = NULL;
        if (variables != 0) {
            selected = malloc((variables + 1) * sizeof(*selected));
            if (selected == NULL) {
                perror("No ejecutado");
                _exit(255);
            }
            for (size_t i = 0; i < variables; i++)
                selected[i] = *FindEnvironmentEntry(environ, tr[i]);
            selected[variables] = NULL;
        }

        char *program = ResolveExecutable(arguments[0]);
        if (program != NULL)
            execve(program, arguments, selected != NULL ? selected : environ);

        perror("No ejecutado");
        free(program);
        free(selected);
        _exit(255);
    }

    while (waitpid(pid, NULL, 0) == -1) {
        if (errno != EINTR) {
            perror("waitpid");
            return;
        }
    }
}
