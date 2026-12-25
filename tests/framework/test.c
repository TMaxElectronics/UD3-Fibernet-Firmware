#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include "test.h"

#define TEST_TIMEOUT_S 5

static TestCase * first = NULL;
static TestCase ** last = &first;

//ASan: exit code of a report, no leak check (the stubs' heap counts blocks itself)
const char * __asan_default_options(void){
    return "detect_leaks=0:exitcode=99:allocator_may_return_null=1";
}

void test_register(TestCase * test){
    *last = test;
    last = &test->next;
}

void test_fail(const char * file, int line, const char * format, ...){
    va_list arg;
    va_start(arg, format);
    printf("    %s:%d: ", file, line);
    vprintf(format, arg);
    printf("\n");
    va_end(arg);
    fflush(stdout);
    _exit(1);
}

void test_checkEq(const char * file, int line, const char * what, long long actual, long long expected){
    if(actual != expected) test_fail(file, line, "%s is %lld (0x%llx), expected %lld (0x%llx)", what, actual, actual, expected, expected);
}

void test_checkStr(const char * file, int line, const char * what, const char * actual, const char * expected){
    if(actual == NULL || strcmp(actual, expected) != 0) test_fail(file, line, "%s is \"%s\", expected \"%s\"", what, actual ? actual : "(NULL)", expected);
}

void test_checkMem(const char * file, int line, const char * what, const void * actual, const void * expected, size_t length){
    const uint8_t * a = actual;
    const uint8_t * e = expected;
    for(size_t i = 0; i < length; i++){
        if(a[i] != e[i]) test_fail(file, line, "%s differs at byte %zu: 0x%02x, expected 0x%02x", what, i, a[i], e[i]);
    }
}

void test_checkContains(const char * file, int line, const char * what, const char * text, const char * part){
    if(strstr(text, part) == NULL) test_fail(file, line, "%s doesn't contain \"%s\". It is: \"%s\"", what, part, text);
}

//returns 1 if the test passed. output gets what it printed
static int runOne(TestCase * test, FILE * output){
    fflush(stdout);
    pid_t pid = fork();
    if(pid == 0){
        dup2(fileno(output), 1);
        dup2(fileno(output), 2);
        alarm(TEST_TIMEOUT_S);
        test->run();
        fflush(stdout);
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    if(WIFSIGNALED(status)){
        fseek(output, 0, SEEK_END);
        if(WTERMSIG(status) == SIGALRM) fprintf(output, "    hangs (stopped after %d s)\n", TEST_TIMEOUT_S);
        else fprintf(output, "    killed by signal %d\n", WTERMSIG(status));
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

int main(int argc, char ** argv){
    const char * area = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
    const char * filter = argc > 1 ? argv[1] : NULL;
    int verbose = getenv("VERBOSE") != NULL;
    int passed = 0, failed = 0, expected = 0;

    for(TestCase * test = first; test != NULL; test = test->next){
        if(filter != NULL && strstr(test->name, filter) == NULL) continue;
        FILE * output = tmpfile();
        int ok = runOne(test, output);

        const char * result = "ok";
        if(test->expectedFailure == NULL){
            if(ok) passed++;
            else{ failed++; result = "FAIL"; }
        }else{
            if(ok){ failed++; result = "UNEXPECTED PASS (bug fixed? then change XFAIL to TEST)"; }
            else{ expected++; result = "expected failure"; }
        }
        printf("  %-62s %s\n", test->name, result);
        if(test->expectedFailure != NULL) printf("      known bug: %s\n", test->expectedFailure);

        if((!ok && test->expectedFailure == NULL) || verbose){
            char line[512];
            fseek(output, 0, SEEK_SET);
            while(fgets(line, sizeof(line), output)) fputs(line, stdout);
        }
        fclose(output);
    }
    printf("%s: %d passed, %d failed, %d expected failures\n\n", area, passed, failed, expected);
    return failed != 0;
}
