#include "test.h"
#include "fox_hunt.h"
#include "usb.h"
#include <setjmp.h>
#include <sys/wait.h>
#include <unistd.h>

const char *__asan_default_options(void) { return "exitcode=42:detect_leaks=0"; }
const char *__ubsan_default_options(void) { return "exitcode=42:print_stacktrace=0"; }

static struct { const char *file, *name, *why; kind_t kind; void (*fn)(void); } tests[256];
static int count;

void test_add(const char *file, const char *name, kind_t kind, const char *why, void (*fn)(void))
{
    if (count == 256) { abort(); }
    tests[count].file = file; tests[count].name = name; tests[count].why = why;
    tests[count].kind = kind; tests[count++].fn = fn;
}

void boot(void)
{
    Settings_Init();
    LED_Init();
    IO_Init();
    USB_Init();
    FoxHunt_Init();
}

int firmware_main(void);
static jmp_buf out;
static unsigned stop_after, first_pass;
static void (*pass_hook)(unsigned);
void sim_main_loop_pass(void)
{
    unsigned pass = iwdg_refreshes - first_pass;
    if (pass_hook) { pass_hook(pass); }
    if (pass >= stop_after) { longjmp(out, 1); }
}
void sim_enter_bootloader(void) { longjmp(out, 2); }
int run_firmware(uint32_t reset_cause, unsigned passes, void (*on_pass)(unsigned pass))
{
    RCC->CSR = reset_cause;
    stop_after = passes;
    first_pass = iwdg_refreshes;
    pass_hook = on_pass;
    int how = setjmp(out);
    if (how == 0) { firmware_main(); }
    return how;
}

int main(int argc, char **argv)
{
    const char *filter = argc > 1 ? argv[1] : "", *file = "";
    int passed = 0, bugs = 0, failed = 0;

    for (int i = 0; i < count; i++) {
        if (!strstr(tests[i].name, filter)) { continue; }
        if (strcmp(file, tests[i].file)) { printf("%s\n", file = tests[i].file); }
        FILE *log = tmpfile();
        fflush(stdout);
        pid_t pid = fork();
        if (pid == 0) {
            dup2(fileno(log), 1);
            dup2(fileno(log), 2);
            alarm(20);
            sim_chip_init();
            tests[i].fn();
            fflush(stdout);
            _Exit(0);
        }
        int st;
        waitpid(pid, &st, 0);
        int code = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
        int bug_code = tests[i].kind == BUG ? EXIT_EXPECT : EXIT_MEMORY;
        bool show = false;
        if (tests[i].kind == NORMAL) {
            if (code == 0) { passed++; printf("  PASS  %s\n", tests[i].name); }
            else { failed++; show = true; printf("  FAIL  %s (exit %d)\n", tests[i].name, code); }
        } else if (code == bug_code) {
            bugs++; printf("  BUG   %s: %s\n", tests[i].name, tests[i].why);
            show = getenv("V") != NULL;
        } else {
            failed++; show = true;
            printf(code == 0 ? "  FAIL  %s: now works, change KNOWN_BUG to TEST\n" : "  FAIL  %s: failed in an unexpected way (exit %d)\n", tests[i].name, code);
        }
        if (show) {
            char line[512];
            rewind(log);
            for (int n = 0; n < 12 && fgets(line, sizeof(line), log); n++) { fputs(line, stdout); }
        }
        fclose(log);
    }
    printf("\n%d passed, %d known bugs reproduced, %d failed\n", passed, bugs, failed);
    return failed || !(passed + bugs);
}
