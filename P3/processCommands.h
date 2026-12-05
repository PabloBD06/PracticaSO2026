// Autor1: Pablo Bea Dopazo login: pablo.bea.dopazo
// Autor2: Szymon Arthur Zieba Glaz login: szymon.zieba

#ifndef PROCESSCOMMANDS_H
#define PROCESSCOMMANDS_H

#include "dynamicList.h"
#include <sys/types.h>
#include <time.h>

enum processType {
    FINISHED,
    STOPPED,
    SIGNALED,
    ACTIVE
};

typedef struct {
    pid_t pid;
    uid_t uid;
    time_t date;
    enum processType status;
    int statusValue;
    char **commandLine;
} process;

/* Shell lifecycle hooks. */
void CleanupSearchPath(void);
void SetMainEnvironment(char **environment, char ***environmentStorage);
void CleanupEnvironmentEntries(void);
void CleanupBackgroundProcesses(tList *backgroundProcesses);

/* Process commands. */
void Cmd_getuid();
void Cmd_setuid(char *tr[]);
void Cmd_prio(char *tr[]);
void Cmd_path(char *tr[]);
void Cmd_showenv(char *tr[]);
void Cmd_showvar(char *tr[]);
void Cmd_changevar(char *tr[]);
void Cmd_fork(char *tr[], tList *backgroundProcesses);
void Cmd_ejec(char *tr[]);
void Cmd_ejecpri(char *tr[]);
void Cmd_pplano(char *tr[]);
void Cmd_pplanopri(char *tr[]);
void Cmd_splano(char *tr[], tList *BackgroundProcesses);
void Cmd_splanopri(char *tr[], tList *BackgroundProcesses);
void Cmd_jobs(char *tr[], tList backgroundProcesses);
void Cmd_deljobs(char *tr[], tList *backgroundProcesses);
void Cmd_externo(char *tr[]);

#endif
