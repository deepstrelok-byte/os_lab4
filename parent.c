#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>

#include "shared.h"

int main(void) {

    printf("Родительский процесс: PID=%ld\n", (long)getpid());

    // Получение имени результирующего файла
    char filename[256];

    printf("Введите имя файла: ");
    fflush(stdout);

    if (fgets(filename, sizeof(filename), stdin) == NULL) {
        fprintf(stderr, "Ошибка чтения имени файла\n");
        return 1;
    }

    // Проверка длины имени файла
    char *newline = strchr(filename, '\n');

    if (newline != NULL) {
        *newline = '\0';
    }
    else if (!feof(stdin)) {
        int ch;

        while ((ch = getchar()) != '\n' && ch != EOF);

        fprintf(stderr, "Слишком длинное имя файла\n");
        return 1;
    }

// Проверка пустого имени
if (filename[0] == '\0') {
    fprintf(stderr, "Пустое имя файла\n");
    return 1;
}

    // Создание временного файла для обмена данными
    char shared_filename[] = "/tmp/lab4_shared_XXXXXX";

    int fd = mkstemp(shared_filename);

    if (fd == -1) {
        perror("mkstemp");
        return 1;
    }

    // Установка размера файла
    if (ftruncate(fd, (off_t)sizeof(SharedData)) == -1) {
        perror("ftruncate");
        close(fd);
        unlink(shared_filename);
        return 1;
    }

    // Отображение файла в память
    SharedData *shared = mmap(
        NULL,
        sizeof(SharedData),
        PROT_READ | PROT_WRITE,
        MAP_SHARED,
        fd,
        0
    );

    if (shared == MAP_FAILED) {
        perror("mmap");
        close(fd);
        unlink(shared_filename);
        return 1;
    }

    // Дескриптор больше не нужен: отображение сохраняется
    if (close(fd) == -1) {
        perror("close");
        munmap(shared, sizeof(SharedData));
        unlink(shared_filename);
        return 1;
    }

    // Инициализация общей памяти
    memset(shared, 0, sizeof(SharedData));

    // Ввод данных
    printf("Вводите числа через пробел.\n");
    printf("Для завершения нажмите Ctrl+D.\n");

    char *line = NULL;
    size_t capacity = 0;
    ssize_t length;

    int input_error = 0;

    while ((length = getline(&line, &capacity, stdin)) != -1) {

        size_t remaining = INPUT_SIZE - 1 - shared->input_length;

        if ((size_t)length > remaining) {
            fprintf(stderr, "Превышен допустимый размер ввода\n");
            input_error = 1;
            break;
        }

        memcpy(
            shared->input + shared->input_length,
            line,
            (size_t)length
        );

        shared->input_length += (size_t)length;
    }

    free(line);

    if (ferror(stdin)) {
        perror("getline");
        input_error = 1;
    }

    if (input_error) {
        munmap(shared, sizeof(SharedData));
        unlink(shared_filename);
        return 1;
    }

    // Завершающий нулевой символ
    shared->input[shared->input_length] = '\0';

    // Синхронизация общей памяти с файлом
    if (msync(shared, sizeof(SharedData), MS_SYNC) == -1) {
        perror("msync");
        munmap(shared, sizeof(SharedData));
        unlink(shared_filename);
        return 1;
    }

    // Перед fork сбрасываем буфер вывода, чтобы он не дублировался
    // в дочернем процессе.
    fflush(stdout);

    // Создание дочернего процесса
    pid_t pid = fork();

    if (pid == -1) {
        perror("fork");
        munmap(shared, sizeof(SharedData));
        unlink(shared_filename);
        return 1;
    }

    if (pid == 0) {

        printf("Дочерний процесс: PID=%ld\n", (long)getpid());
        fflush(stdout);

        // Запуск отдельной программы
        execl(
            "./child",
            "child",
            shared_filename,
            filename,
            (char *)NULL
        );

        perror("execl");
        _exit(127);
    }

    printf("Создан дочерний процесс с PID=%ld\n", (long)pid);

    // Ожидание завершения дочернего процесса
    int wait_status;

    while (waitpid(pid, &wait_status, 0) == -1) {

        if (errno == EINTR)
            continue;

        perror("waitpid");

        munmap(shared, sizeof(SharedData));
        unlink(shared_filename);

        return 1;
    }

    // Проверка результата работы ребёнка
    if (WIFEXITED(wait_status)) {

        int exit_code = WEXITSTATUS(wait_status);

        if (exit_code == 0 && shared->status == STATUS_SUCCESS) {

            printf("\nОбработка завершена успешно\n");
            printf("Результаты записаны в файл: %s\n", filename);
        }
        else {

            switch (shared->status) {

                case STATUS_INPUT_ERROR:
                    printf("\nОшибка обработки строки %d\n",
                           shared->error_line);
                    break;

                case STATUS_OUTPUT_ERROR:
                    printf("\nОшибка записи в результирующий файл\n");
                    break;

                case STATUS_READ_ERROR:
                    printf("\nОшибка чтения входных данных\n");
                    break;

                case STATUS_INTERNAL_ERROR:
                    printf("\nВнутренняя ошибка дочернего процесса\n");
                    break;

                default:
                    printf("\nДочерний процесс завершился с кодом %d\n",
                           exit_code);
                    break;
            }
        }
    }
    else if (WIFSIGNALED(wait_status)) {

        printf("\nДочерний процесс завершился по сигналу %d\n",
               WTERMSIG(wait_status));
    }
    else {

        printf("\nНеизвестное состояние дочернего процесса\n");
    }

    // Освобождение отображённой памяти
    if (munmap(shared, sizeof(SharedData)) == -1)
        perror("munmap");

    // Удаление временного файла
    if (unlink(shared_filename) == -1)
        perror("unlink");

    return 0;
}