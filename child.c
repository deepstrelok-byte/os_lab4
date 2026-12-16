#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>

#include "shared.h"

// Запись статуса в общую память
static int set_status(SharedData *shared, int status, int error_line) {

    shared->status = status;
    shared->error_line = error_line;

    if (msync(shared, sizeof(SharedData), MS_SYNC) == -1) {
        perror("msync");
        return -1;
    }

    return 0;
}

int main(int argc, char *argv[]) {

    // Проверка аргументов командной строки
    if (argc != 3) {
        fprintf(stderr, "Ошибка аргументов командной строки\n");
        return 1;
    }

    // Открытие файла общей памяти
    int fd = open(argv[1], O_RDWR);

    if (fd == -1) {
        perror("open");
        return 1;
    }

    // Проверка размера файла
    struct stat file_info;

    if (fstat(fd, &file_info) == -1) {
        perror("fstat");
        close(fd);
        return 1;
    }

    if (file_info.st_size < (off_t)sizeof(SharedData)) {
        fprintf(stderr, "Некорректный размер файла\n");
        close(fd);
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
        return 1;
    }

    // Закрытие файлового дескриптора
    if (close(fd) == -1) {
        perror("close");
        munmap(shared, sizeof(SharedData));
        return 1;
    }

    // Проверка длины входных данных
    if (shared->input_length >= INPUT_SIZE) {
        fprintf(stderr, "Некорректная длина входных данных");

        set_status(shared, STATUS_INTERNAL_ERROR, 0);
        munmap(shared, sizeof(SharedData));

        return 1;
    }

    // Создание имени временного результирующего файла
    size_t filename_length = strlen(argv[2]);

    if (filename_length > SIZE_MAX - 12) {
        fprintf(stderr, "Слишком длинное имя файла\n");

        set_status(shared, STATUS_OUTPUT_ERROR, 0);
        munmap(shared, sizeof(SharedData));

        return 3;
    }

    char *temp_filename = malloc(filename_length + 12);

    if (temp_filename == NULL) {
        perror("malloc");

        set_status(shared, STATUS_INTERNAL_ERROR, 0);
        munmap(shared, sizeof(SharedData));

        return 1;
    }

    snprintf(
        temp_filename,
        filename_length + 12,
        "%s.tmp.XXXXXX",
        argv[2]
    );

    // Создание временного файла
    int output_fd = mkstemp(temp_filename);

    if (output_fd == -1) {
        perror("mkstemp");

        free(temp_filename);

        set_status(shared, STATUS_OUTPUT_ERROR, 0);
        munmap(shared, sizeof(SharedData));

        return 3;
    }

    // Преобразование файлового дескриптора в поток
    FILE *file = fdopen(output_fd, "w");

    if (file == NULL) {
        perror("fdopen");

        close(output_fd);
        unlink(temp_filename);
        free(temp_filename);

        set_status(shared, STATUS_OUTPUT_ERROR, 0);
        munmap(shared, sizeof(SharedData));

        return 3;
    }

    // Создание потока чтения из общей памяти
    FILE *input = NULL;

    if (shared->input_length > 0) {

        input = fmemopen(
            shared->input,
            shared->input_length,
            "r"
        );

        if (input == NULL) {
            perror("fmemopen");

            fclose(file);
            unlink(temp_filename);
            free(temp_filename);

            set_status(shared, STATUS_READ_ERROR, 0);
            munmap(shared, sizeof(SharedData));

            return 4;
        }
    }

    char *line = NULL;
    size_t capacity = 0;
    ssize_t length;

    int line_number = 0;
    int processing_status = STATUS_SUCCESS;

    // Обработка входных строк
    while (input != NULL &&
           (length = getline(&line, &capacity, input)) != -1) {

        (void)length;

        line_number++;

        char *ptr = line;

        float sum = 0.0f;
        int count = 0;
        int error = 0;

        // Обработка всех чисел в строке
        while (*ptr != '\0') {

            // Пропуск пробельных символов
            while (isspace((unsigned char)*ptr))
                ptr++;

            if (*ptr == '\0')
                break;

            // Преобразование текста в число
            errno = 0;

            char *end;

            float number = strtof(ptr, &end);

            if (end == ptr || errno == ERANGE ||
                !isfinite(number)) {

                error = 1;
                break;
            }

            // Проверка переполнения суммы
            float new_sum = sum + number;

            if (!isfinite(new_sum)) {
                error = 1;
                break;
            }

            sum = new_sum;
            count++;

            ptr = end;

            // Проверка разделителя между числами
            if (*ptr != '\0' &&
                !isspace((unsigned char)*ptr)) {

                error = 1;
                break;
            }
        }

        // Проверка корректности строки
        if (error || count == 0) {

            processing_status = STATUS_INPUT_ERROR;
            break;
        }

        // Запись суммы в результирующий файл
        if (fprintf(file, "%.9g\n", (double)sum) < 0) {

            processing_status = STATUS_OUTPUT_ERROR;
            break;
        }
    }

    // Проверка ошибок чтения
    if (processing_status == STATUS_SUCCESS &&
        input != NULL && ferror(input)) {

        processing_status = STATUS_READ_ERROR;
    }

    // Освобождение ресурсов чтения
    free(line);

    if (input != NULL) {

        if (fclose(input) == EOF) {
            perror("fclose input");

            if (processing_status == STATUS_SUCCESS)
                processing_status = STATUS_READ_ERROR;
        }
    }

    // Закрытие результирующего потока
    if (fclose(file) == EOF) {
        perror("fclose output");

        if (processing_status == STATUS_SUCCESS)
            processing_status = STATUS_OUTPUT_ERROR;
    }

    // При ошибке удаляем временный файл
    if (processing_status != STATUS_SUCCESS) {

        if (unlink(temp_filename) == -1)
            perror("unlink");

        free(temp_filename);

        int result = set_status(
            shared,
            processing_status,
            processing_status == STATUS_INPUT_ERROR ?
                line_number : 0
        );

        if (munmap(shared, sizeof(SharedData)) == -1)
            perror("munmap");

        if (result == -1)
            return 1;

        return processing_status;
    }

    // Атомарная замена результирующего файла
    if (rename(temp_filename, argv[2]) == -1) {
        perror("rename");

        unlink(temp_filename);
        free(temp_filename);

        int result = set_status(shared, STATUS_OUTPUT_ERROR, 0);

        if (munmap(shared, sizeof(SharedData)) == -1)
            perror("munmap");

        if (result == -1)
            return 1;

        return 3;
    }

    free(temp_filename);

    // Установка статуса успешного завершения
    if (set_status(shared, STATUS_SUCCESS, 0) == -1) {

        munmap(shared, sizeof(SharedData));
        return 1;
    }

    // Освобождение отображённой памяти
    if (munmap(shared, sizeof(SharedData)) == -1) {
        perror("munmap");
        return 1;
    }

    return 0;
}