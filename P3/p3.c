// Autor1: Pablo Bea Dopazo login: pablo.bea.dopazo
// Autor2: Szymon Arthur Zieba Glaz login: szymon.zieba

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dynamicList.h"
#include "memoryCommands.h"
#include "processCommands.h"
#include "shellCommands.h"

#define MAXENTRADA 2048

tList FicherosAbiertos;
tList MemoriaAlocada;
tList BackgroundProcesses;

/**************************SHELL**************************/
void DecidirComando(char *tr[], char *ent[]) {
    (void)ent;
    if (tr[0] == NULL)
        return;
    if (!strcmp(tr[0], "quit") || !strcmp(tr[0], "exit") || !strcmp(tr[0], "bye")) {
        VaciarFicherosAbiertos(&FicherosAbiertos);
        VaciarMemoria(&MemoriaAlocada);
        CleanupBackgroundProcesses(&BackgroundProcesses);
        CleanupEnvironmentEntries();
        exit(0);
    } else if (!strcmp(tr[0], "date")) Cmd_date(tr[1]);
    else if (!strcmp(tr[0], "pid")) Cmd_pid(tr[1]);
    else if (!strcmp(tr[0], "authors")) Cmd_autores(tr[1]);
    else if (!strcmp(tr[0], "sysinfo")) Cmd_sysinfo();
    else if (!strcmp(tr[0], "help")) Cmd_help(tr[1]);
    else if (!strcmp(tr[0], "pwd")) Cmd_chdir(NULL);
    else if (!strcmp(tr[0], "chdir")) Cmd_chdir(tr[1]);
    else if (!strcmp(tr[0], "open")) Cmd_open(&tr[1], &FicherosAbiertos);
    else if (!strcmp(tr[0], "close")) Cmd_close(&tr[1], &FicherosAbiertos);
    else if (!strcmp(tr[0], "listopen")) Cmd_listopen(&FicherosAbiertos);
    else if (!strcmp(tr[0], "dup")) Cmd_dup(&tr[1], &FicherosAbiertos);
    else if (!strcmp(tr[0], "lseek")) Cmd_lseek(&tr[1]);
    else if (!strcmp(tr[0], "readstr")) Cmd_readstr(&tr[1]);
    else if (!strcmp(tr[0], "writestr")) Cmd_writestr(&tr[1]);
    else if (!strcmp(tr[0], "makefile")) Cmd_makefile(tr[1]);
    else if (!strcmp(tr[0], "makedir")) Cmd_makedir(tr[1]);
    else if (!strcmp(tr[0], "delete")) Cmd_delete(&tr[1]);
    else if (!strcmp(tr[0], "deltree")) Cmd_deltree(&tr[1]);
    else if (!strcmp(tr[0], "listfile")) Cmd_listfile(&tr[1]);
    else if (!strcmp(tr[0], "list")) Cmd_list(&tr[1]);
    else if (!strcmp(tr[0], "allocate")) Cmd_allocate(&tr[1], &MemoriaAlocada, &FicherosAbiertos);
    else if (!strcmp(tr[0], "deallocate")) Cmd_deallocate(&tr[1], &MemoriaAlocada, &FicherosAbiertos);
    else if (!strcmp(tr[0], "i-o")) Cmd_io(&tr[1]);
    else if (!strcmp(tr[0], "memory")) Cmd_memory(&tr[1], &MemoriaAlocada);
    else if (!strcmp(tr[0], "read")) Cmd_write(&tr[1]);
    else if (!strcmp(tr[0], "write")) Cmd_read(&tr[1]);
    else if (!strcmp(tr[0], "recurse")) Cmd_recurse(&tr[1]);
    else if (!strcmp(tr[0], "memfill")) Cmd_memfill(&tr[1]);
    else if (!strcmp(tr[0], "memdump")) Cmd_memdump(&tr[1]);
    else if (!strcmp(tr[0], "getuid")) Cmd_getuid();
    else if (!strcmp(tr[0], "setuid")) Cmd_setuid(&tr[1]);
    else if (!strcmp(tr[0], "prio")) Cmd_prio(&tr[1]);
    else if (!strcmp(tr[0], "path")) Cmd_path(&tr[1]);
    else if (!strcmp(tr[0], "showenv")) Cmd_showenv(&tr[1]);
    else if (!strcmp(tr[0], "showvar")) Cmd_showvar(&tr[1]);
    else if (!strcmp(tr[0], "changevar")) Cmd_changevar(&tr[1]);
    else if (!strcmp(tr[0], "fork")) Cmd_fork(&tr[1], &BackgroundProcesses);
    else if (!strcmp(tr[0], "ejec")) Cmd_ejec(&tr[1]);
    else if (!strcmp(tr[0], "ejecpri")) Cmd_ejecpri(&tr[1]);
    else if (!strcmp(tr[0], "pplano")) Cmd_pplano(&tr[1]);
    else if (!strcmp(tr[0], "pplanopri")) Cmd_pplanopri(&tr[1]);
    else if (!strcmp(tr[0], "splano")) Cmd_splano(&tr[1], &BackgroundProcesses);
    else if (!strcmp(tr[0], "splanopri")) Cmd_splanopri(&tr[1], &BackgroundProcesses);
    else if (!strcmp(tr[0], "jobs")) Cmd_jobs(&tr[1], BackgroundProcesses);
    else if (!strcmp(tr[0], "deljobs")) Cmd_deljobs(&tr[1], &BackgroundProcesses);
    else
        Cmd_externo(tr);
}

int TrocearCadena(char *cadena, char *trozos[]) {
    int i = 1;
    if ((trozos[0] = strtok(cadena, " \n\t")) == NULL)
        return 0;
    while ((trozos[i] = strtok(NULL, " \n\t")) != NULL)
        i++;
    return i;
}

void ProcesarEntrada(char *entrada, char *ent[]) {
    char *tr[MAXENTRADA / 2 + 1];
    if (TrocearCadena(entrada, tr) == 0)
        return;
    DecidirComando(tr, ent);
}

int main(int argc, char *argv[], char *ent[]) {
    (void)argc;
    (void)argv;
    char entrada[MAXENTRADA];

    /* Padre e hija comparten la entrada, incluso si llega por una tubería. */
    setvbuf(stdin, NULL, _IONBF, 0);
    SetMainEnvironment(ent, &ent);
    InicializarFicherosAbiertos(&FicherosAbiertos);
    createEmptyList(&MemoriaAlocada);
    createEmptyList(&BackgroundProcesses);
    while (1) {
        printf("-> ");
        if (fgets(entrada, MAXENTRADA, stdin) == NULL)
            break;

        ProcesarEntrada(entrada, ent);
    }

    VaciarFicherosAbiertos(&FicherosAbiertos);
    VaciarMemoria(&MemoriaAlocada);
    CleanupBackgroundProcesses(&BackgroundProcesses);
    CleanupEnvironmentEntries();

    return 0;
}
