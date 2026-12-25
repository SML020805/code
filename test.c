#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
#endif

#define DATA_FILE "students.tsv"
#define TEMP_FILE "students.tsv.tmp"

enum { MAX_STUDENTS = 200, ID_SIZE = 24, NAME_SIZE = 96, LINE_SIZE = 256 };

typedef struct {
    char id[ID_SIZE];
    char name[NAME_SIZE];
    double score;
} Student;

typedef struct {
    Student items[MAX_STUDENTS];
    size_t count;
} StudentList;

typedef enum { LINE_OK, LINE_END, LINE_INVALID } LineResult;

static LineResult read_line(FILE *file, char line[LINE_SIZE])
{
    size_t length = 0;
    bool invalid = false;
    int ch;

    while ((ch = fgetc(file)) != EOF && ch != '\n') {
        if (ch == '\0' || length == LINE_SIZE - 1) {
            invalid = true;
        } else {
            line[length++] = (char)ch;
        }
    }
    if (ferror(file) || (ch == EOF && length == 0 && !invalid)) {
        return LINE_END;
    }
    if (length > 0 && line[length - 1] == '\r') {
        --length;
    }
    line[length] = '\0';
    return invalid ? LINE_INVALID : LINE_OK;
}

static LineResult read_input(char line[LINE_SIZE])
{
#ifdef _WIN32
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode;

    if (GetConsoleMode(input, &mode)) {
        // Read Chinese text directly as UTF-16 from the Windows console.
        wchar_t wide[LINE_SIZE];
        DWORD length;

        if (!ReadConsoleW(input, wide, LINE_SIZE, &length, NULL) || length == 0) {
            return LINE_END;
        }
        if (wide[length - 1] != L'\n') {
            do {
                if (!ReadConsoleW(input, wide, LINE_SIZE, &length, NULL) ||
                    length == 0) {
                    return LINE_END;
                }
            } while (wide[length - 1] != L'\n');
            return LINE_INVALID;
        }

        --length;
        if (length > 0 && wide[length - 1] == L'\r') {
            --length;
        }
        if (length == 1 && wide[0] == 26) {
            return LINE_END;
        }
        if (length == 0) {
            line[0] = '\0';
            return LINE_OK;
        }
        int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, (int)length, line,
                                        LINE_SIZE - 1, NULL, NULL);
        if (bytes == 0 || memchr(line, '\0', (size_t)bytes) != NULL) {
            return LINE_INVALID;
        }
        line[bytes] = '\0';
        return LINE_OK;
    }
#endif
    return read_line(stdin, line);
}

static bool prompt(const char *message, char line[LINE_SIZE])
{
    for (;;) {
        fputs(message, stdout);
        fflush(stdout);

        LineResult result = read_input(line);
        if (result == LINE_END) {
            return false;
        }
        if (result == LINE_INVALID) {
            puts("输入过长或包含无效字符，请重试。");
            continue;
        }

        char *start = line;
        while (isspace((unsigned char)*start)) {
            ++start;
        }
        size_t length = strlen(start);
        while (length > 0 && isspace((unsigned char)start[length - 1])) {
            --length;
        }
        memmove(line, start, length);
        line[length] = '\0';
        return true;
    }
}

static bool valid_id(const char *id)
{
    const char allowed[] =
        "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_-";
    size_t length = strlen(id);
    return length > 0 && length < ID_SIZE && strspn(id, allowed) == length;
}

static bool valid_name(const char *name)
{
    size_t length = strlen(name);
    if (length == 0 || length >= NAME_SIZE || strspn(name, " ") == length) {
        return false;
    }
    for (const unsigned char *ch = (const unsigned char *)name; *ch; ++ch) {
        if (*ch < 32 || *ch == 127) {
            return false;
        }
    }
    return true;
}

static bool parse_score(const char *text, double *score)
{
    char *end;
    errno = 0;
    double value = strtod(text, &end);
    if (end == text || *end != '\0' || errno == ERANGE ||
        !(value >= 0.0 && value <= 100.0)) {
        return false;
    }
    *score = value;
    return true;
}


static int find_student(const StudentList *students, const char *id)
{
    for (size_t i = 0; i < students->count; ++i) {
        if (strcmp(students->items[i].id, id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static bool load_students(StudentList *students)
{
    FILE *file = fopen(DATA_FILE, "rb");
    if (file == NULL) {
        if (errno == ENOENT) {
            return true;
        }
        fprintf(stderr, "无法打开 %s。\n", DATA_FILE);
        return false;
    }

    char line[LINE_SIZE];
    LineResult result;
    while ((result = read_line(file, line)) != LINE_END) {
        char *name = strchr(line, '\t');
        char *score_text = name == NULL ? NULL : strchr(name + 1, '\t');
        if (result != LINE_OK || score_text == NULL ||
            students->count == MAX_STUDENTS) {
            break;
        }
        *name++ = '\0';
        *score_text++ = '\0';

        Student student = {0};
        if (!valid_id(line) || !valid_name(name) ||
            !parse_score(score_text, &student.score) ||
            find_student(students, line) >= 0) {
            break;
        }
        strcpy(student.id, line);
        strcpy(student.name, name);
        students->items[students->count++] = student;
    }

    bool success = result == LINE_END && !ferror(file);
    if (fclose(file) != 0) {
        success = false;
    }
    if (!success) {
        fprintf(stderr, "无法完整读取 %s，请检查第 %u 行附近的数据。\n",
                DATA_FILE, (unsigned)students->count + 1);
    }
    return success;
}

static bool save_students(const StudentList *students)
{
#ifdef _WIN32
    int descriptor = _open(TEMP_FILE, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
                           _S_IREAD | _S_IWRITE);
    if (descriptor == -1) {
        return false;
    }
    FILE *file = _fdopen(descriptor, "wb");
    if (file == NULL) {
        _close(descriptor);
        remove(TEMP_FILE);
        return false;
    }
#else
    FILE *file = fopen(TEMP_FILE, "wbx");
    if (file == NULL) {
        return false;
    }
#endif

    bool success = true;
    for (size_t i = 0; i < students->count; ++i) {
        const Student *student = &students->items[i];
        if (fprintf(file, "%s\t%s\t%.17g\n", student->id, student->name,
                    student->score) < 0) {
            success = false;
            break;
        }
    }
    if (fclose(file) != 0) {
        success = false;
    }
    if (success) {
#ifdef _WIN32
        success = MoveFileExA(TEMP_FILE, DATA_FILE, MOVEFILE_REPLACE_EXISTING) != 0;
#else
        success = rename(TEMP_FILE, DATA_FILE) == 0;
#endif
    }
    if (!success) {
        remove(TEMP_FILE);
    }
    return success;
}

static void print_student(const Student *student)
{
    printf("学号 %s | 姓名 %s | 成绩 %.2f\n",
           student->id, student->name, student->score);
}

static int lookup_student(const StudentList *students)
{
    char id[LINE_SIZE];
    if (!prompt("请输入学号：", id)) {
        return -1;
    }
    int index = find_student(students, id);
    if (index < 0) {
        puts("未找到该学号。");
    }
    return index;
}

static bool input_details(Student *student)
{
    char line[LINE_SIZE];
    do {
        if (!prompt("请输入姓名：", line)) {
            return false;
        }
        if (valid_name(line)) {
            break;
        }
        puts("姓名不能为空、过长或包含控制字符。");
    } while (true);
    strcpy(student->name, line);

    while (prompt("请输入成绩（0–100）：", line)) {
        if (parse_score(line, &student->score)) {
            return true;
        }
        puts("请输入 0 到 100 之间的数字。");
    }
    return false;
}

static bool add_student(StudentList *students)
{
    if (students->count == MAX_STUDENTS) {
        puts("学生记录已满。");
        return false;
    }

    char id[LINE_SIZE];
    while (prompt("请输入新学号：", id)) {
        if (!valid_id(id)) {
            puts("学号须为 1 到 23 位，可使用字母、数字、下划线和连字符。");
        } else if (find_student(students, id) >= 0) {
            puts("该学号已存在。");
        } else {
            Student student = {0};
            strcpy(student.id, id);
            if (!input_details(&student)) {
                return false;
            }
            students->items[students->count++] = student;
            return true;
        }
    }
    return false;
}

static bool edit_student(StudentList *students)
{
    int index = lookup_student(students);
    if (index < 0) {
        return false;
    }
    print_student(&students->items[index]);
    return input_details(&students->items[index]);
}

static bool delete_student(StudentList *students)
{
    int index = lookup_student(students);
    if (index < 0) {
        return false;
    }
    size_t position = (size_t)index;
    print_student(&students->items[position]);

    char answer[LINE_SIZE];
    if (!prompt("确认删除？输入 y 确认：", answer)) {
        return false;
    }
    if (strcmp(answer, "y") != 0 && strcmp(answer, "Y") != 0) {
        puts("已取消删除。");
        return false;
    }
    size_t following = students->count - position - 1;
    memmove(&students->items[position], &students->items[position + 1],
            following * sizeof(students->items[0]));
    --students->count;
    return true;
}

static void print_statistics(const StudentList *students)
{
    if (students->count == 0) {
        puts("暂无成绩可统计。");
        return;
    }

    double total = 0;
    double minimum = students->items[0].score;
    double maximum = minimum;
    size_t passed = 0;
    for (size_t i = 0; i < students->count; ++i) {
        double score = students->items[i].score;
        total += score;
        if (score < minimum) {
            minimum = score;
        }
        if (score > maximum) {
            maximum = score;
        }
        if (score >= 60) {
            ++passed;
        }
    }
    printf("人数 %u | 平均分 %.2f | 最高分 %.2f | 最低分 %.2f\n",
           (unsigned)students->count, total / students->count, maximum, minimum);
    printf("及格人数（60 分及以上）%u | 及格率 %.1f%%\n", (unsigned)passed,
           100.0 * passed / students->count);
}

int main(void)
{
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    StudentList students = {0};
    if (!load_students(&students)) {
        return EXIT_FAILURE;
    }

    for (;;) {
        puts("\n===== 学生管理系统 =====\n"
             "1. 添加学生\n"
             "2. 查看全部\n"
             "3. 按学号查询\n"
             "4. 修改姓名和成绩\n"
             "5. 删除学生\n"
             "6. 成绩统计\n"
             "0. 退出");

        char choice[LINE_SIZE];
        if (!prompt("请选择：", choice) || strcmp(choice, "0") == 0) {
            return EXIT_SUCCESS;
        }
        if (strlen(choice) != 1) {
            puts("请选择有效的菜单编号。");
            continue;
        }

        switch (choice[0]) {
            case '1':
            case '4':
            case '5': {
                StudentList updated = students;
                bool changed;
                if (choice[0] == '1') {
                    changed = add_student(&updated);
                } else if (choice[0] == '4') {
                    changed = edit_student(&updated);
                } else {
                    changed = delete_student(&updated);
                }
                if (changed) {
                    if (save_students(&updated)) {
                        students = updated;
                        puts("已保存。");
                    } else {
                        fprintf(stderr, "保存 %s 失败，取消本次修改。\n", DATA_FILE);
                    }
                }
                break;
            }
            case '2':
                if (students.count == 0) {
                    puts("暂无学生记录。");
                }
                for (size_t i = 0; i < students.count; ++i) {
                    print_student(&students.items[i]);
                }
                break;
            case '3': {
                int index = lookup_student(&students);
                if (index >= 0) {
                    print_student(&students.items[index]);
                }
                break;
            }
            case '6':
                print_statistics(&students);
                break;
            default:
                puts("请选择有效的菜单编号。");
                break;
        }
    }
}
