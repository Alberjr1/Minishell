#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/stat.h>

#include "parser.h"

#define PROMPT "msh> "
#define MAX_LINE 1024
#define MAX_JOBS 100
#define SHM_NAME "/job_shm"

typedef struct {
    int id;
    pid_t pid;
    char status[20];
    char command[256];
} job_t;

// Array global de trabajos
job_t jobs[MAX_JOBS];
int job_count;

void fg_job(const long int job_id) {
    int i;
    int status;
    for (i = 0; i < job_count; i++) {
        if (jobs[i].id == job_id) {
            waitpid(jobs[i].pid, &status, WUNTRACED);
            strcpy(jobs[i].status, "Done");
            return;
        }
    }
    fprintf(stderr, "fg: job %ld not found\n", job_id);
}

// Manejador de señales para SIGCHLD
void sigchld_handler(int sig) {
    int status;
    pid_t pid;
    int i;

    // Comprobar si hay trabajos terminados
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        // Actualizar el estado de los trabajos
        for (i = 0; i < job_count; i++) {
            if (jobs[i].pid == pid) {
                if (WIFEXITED(status) || WIFSIGNALED(status)) {
                    strcpy(jobs[i].status, "Done");
                } else if (WIFSTOPPED(status)) {
                    strcpy(jobs[i].status, "Stopped");
                }
                break;
            }
        }
    }
}


void add_job(const pid_t pid, const char *command) {
    if (job_count < MAX_JOBS) {
        jobs[job_count].id = job_count + 1;
        jobs[job_count].pid = pid;
        strcpy(jobs[job_count].status, "Running");
        strncpy(jobs[job_count].command, command, 255);
        jobs[job_count].command[255] = '\0'; // asegurar que la cadena esté terminada (por si acaso)

        printf("[%d]+  %s %s &\n", jobs[job_count].id, jobs[job_count].status, jobs[job_count].command);

        job_count++;

        printf("current job count: %d\n", job_count);
    } else {
        fprintf(stderr, "Job list is full\n");
    }
}

void show_jobs() {
    int i;
    printf("jobs: %d\n", job_count);
    for (i = 0; i < job_count; i++) {
        printf("[%d]+  %s %s\n", jobs[i].id, jobs[i].status, jobs[i].command);
    }
}

// Manejador de señales para SIGINT (Ctrl+C)
void sigint_handler(int sig) {
    printf("\n");
    printf(PROMPT);
    fflush(stdout);
}

// Redirige la entrada, salida y error estándar según las especificaciones de la línea
int apply_redirections(const tline *line) {
    int fd;
    // Redirección de la entrada
    if (line->redirect_input != NULL) {
        fd = open(line->redirect_input, O_RDONLY);
        if (fd < 0) {
            fprintf(stderr, "%s: Error. %s\n", line->redirect_input, strerror(errno));
            return -1;
        }
        dup2(fd, STDIN_FILENO);
        close(fd);
    }

    // Redirección de la salida
    if (line->redirect_output != NULL) {
        fd = open(line->redirect_output, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd < 0) {
            fprintf(stderr, "%s: Error. %s\n", line->redirect_output, strerror(errno));
            return -1;
        }
        dup2(fd, STDOUT_FILENO);
        close(fd);
    }

    // Redirección del error
    if (line->redirect_error != NULL) {
        fd = open(line->redirect_error, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd < 0) {
            fprintf(stderr, "%s: Error. %s\n", line->redirect_error, strerror(errno));
            return -1;
        }
        dup2(fd, STDERR_FILENO);
        close(fd);
    }

    return 0;
}

// Ejecuta un comando interno (cd, exit, jobs, fg)
int execute_builtin(const tcommand *cmd) {
    mode_t mask;
    if (strcmp(cmd->argv[0], "cd") == 0) {
        if (cmd->argc == 1) {
            if (chdir(getenv("HOME")) != 0) {
                perror("cd");
            }
        } else if (cmd->argc == 2) {
            if (chdir(cmd->argv[1]) != 0) {
                perror("cd");
            }
        }
        else {
            fprintf(stderr, "Usage: cd [directory]\n");
        }

        return 1;
    } else if (strcmp(cmd->argv[0], "exit") == 0) {
        exit(0);
    } else if (strcmp(cmd->argv[0], "jobs") == 0) {
        show_jobs();
        return 1;
    }else if(strcmp(cmd->argv[0], "umask") == 0){
        if(cmd->argc == 1){
            mask = umask(0);
            printf("0%03o\n", mask);
        }else if(cmd->argc == 2){
            umask(strtol(cmd->argv[1], NULL, 8));
        }else{
            fprintf(stderr, "Usage: umask [mask]\n");
        }
        return 1;

    }
    else if (strcmp(cmd->argv[0], "fg") == 0) {
        if (cmd->argc != 2) {
            fprintf(stderr, "Usage: fg <job_id>\n");
            return 1;
        }
        else {
            fg_job(strtol(cmd->argv[1], NULL, 10));
            return 1;
        }
    }
    return 0;
}

// Ejecutar un comando externo
void execute_command(const tcommand *cmd, const int in_fd, const int out_fd, const int err_fd) {
    if (cmd->filename == NULL) {
        fprintf(stderr, "%s: No se encuentra el mandato\n", cmd->argv[0]);
        exit(1);
    }

    // Redirigir la entrada, salida y error estándar si hace falta
    if (in_fd != STDIN_FILENO) {
        dup2(in_fd, STDIN_FILENO);
        close(in_fd);
    }
    if (out_fd != STDOUT_FILENO) {
        dup2(out_fd, STDOUT_FILENO);
        close(out_fd);
    }
    if (err_fd != STDERR_FILENO) {
        dup2(err_fd, STDERR_FILENO);
        close(err_fd);
    }

    // Ejecutar el comando
    execvp(cmd->filename, cmd->argv);
    // Si execvp() devuelve, ha habido un error
    fprintf(stderr, "%s: No se encuentra el mandato\n", cmd->argv[0]);
    exit(1);
}

// Ejecutar una línea de comandos
void execute_pipeline(const tline *line) {
    int in_fd = STDIN_FILENO, out_fd;
    const int err_fd = STDERR_FILENO;
    int pipe_fds[2];
    pid_t pid;
    int status;
    int i;

    const int saved_stdin = dup(STDIN_FILENO);
    const int saved_stdout = dup(STDOUT_FILENO);
    const int saved_stderr = dup(STDERR_FILENO);

    // Aplicar las redirecciones al principio
    if (apply_redirections(line) < 0) {
        return;
    }

    for (i = 0; i < line->ncommands; i++) {
        // Si el comando es interno, ejecutarlo y pasar al siguiente
        if (execute_builtin(&line->commands[i])) {
            continue;
        }

        // Preparar el descriptor de archivo de salida
        if (i < line->ncommands - 1) {
            if (pipe(pipe_fds) < 0) {
                perror("pipe");
                return;
            }
            out_fd = pipe_fds[1];
        } else {
            out_fd = STDOUT_FILENO;
        }

        // Fork para ejecutar el comando
        pid = fork();
        if (pid < 0) {
            perror("fork");
            return;
        } else if (pid == 0) {
            // Hijo
            if (i < line->ncommands - 1) close(pipe_fds[0]); // Cerrar el extremo de lectura del pipe
            execute_command(&line->commands[i], in_fd, out_fd, err_fd);
        } else {
            // Padre: cerrar los descriptores de archivo que no se necesitan
            if (in_fd != STDIN_FILENO) close(in_fd);
            if (out_fd != STDOUT_FILENO) close(out_fd);

            if (i < line->ncommands - 1) {
                close(pipe_fds[1]);
                in_fd = pipe_fds[0]; // El siguiente comando lee de este
            }

            // Añadir el trabajo a la lista de trabajos si hace falte
            if (line->background) {
                add_job(pid, line->commands[i].argv[0]);
            } else {
                // Si no, esperar a que termine
                waitpid(pid, &status, 0);
            }
        }
    }

    // Restaurar la entrada y salida estándar
    dup2(saved_stdin, STDIN_FILENO);
    dup2(saved_stdout, STDOUT_FILENO);
    dup2(saved_stderr, STDERR_FILENO);

    // Cerrar los descriptores de archivo duplicados
    close(saved_stdin);
    close(saved_stdout);
    close(saved_stderr);
}


int main() {
    char input[MAX_LINE];
    tline *line;
    struct sigaction sa;
    
    sa.sa_handler = sigchld_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    sigaction(SIGCHLD, &sa, NULL);

    signal(SIGINT, sigint_handler);

    while (1) {
        printf(PROMPT);
        fflush(stdout);

        fgets(input, MAX_LINE, stdin);

        line = tokenize(input);
        if (line == NULL || line->ncommands == 0) continue;


        if(strcmp(line->commands[0].argv[0], "exit") == 0){
            break;
        }
        execute_pipeline(line);
    }
    return 0;
}
