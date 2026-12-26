/*
 * Parsing and text helpers: Intel HEX (THex.c), config files (ini.c), the terminal's command line (TTerm) with the
 * Fibernet's configuration, number parsing and byte order (utilH), the CPU load for top (System.c).
 */
#include <stdio.h>
#include <string.h>
#include "test.h"
#include "stub_rtos.h"
#include "stub_drivers.h"
#include "stub_fs.h"
#include "THex.h"
#include "ini.h"
#include "System.h"
#include "TTerm.h"
#include "TTerm_cwd.h"
#include "util.h"
#include "SerialLink.h"

//----------------------------------------------------------------------------------------------------------- Intel HEX
static uint32_t hex(THexFileInfo * info, const char * line, uint32_t * length, uint8_t * data){
    char copy[300];
    strcpy(copy, line);
    return THEX_parseString(info, copy, length, data);
}

TEST(hex_data_record){
    THexFileInfo info = {0x1d000000};
    uint8_t data[THEX_MAX_DATA];
    uint32_t length = 0;
    CHECK_EQ(hex(&info, ":0401000001020aFfef\r\n", &length, data), 0x1d000100);
    CHECK_EQ(length, 4);
    CHECK_MEM(data, "\x01\x02\x0a\xff", 4);
}

TEST(hex_line_endings){
    CHECK_EQ(hex(NULL, ":00000001FF\r\n", NULL, NULL), THEX_OK);
    CHECK_EQ(hex(NULL, ":00000001FF\n", NULL, NULL), THEX_OK);
    CHECK_EQ(hex(NULL, ":00000001FF", NULL, NULL), THEX_OK);
}

TEST(hex_extended_address){
    THexFileInfo info = {0};
    uint8_t data[THEX_MAX_DATA];
    uint32_t length;
    CHECK_EQ(hex(&info, ":020000041D02DB", NULL, NULL), THEX_OK);
    CHECK_EQ(info.addressOffset, 0x1d020000);
    CHECK_EQ(hex(&info, ":02123400AABB53", &length, data), 0x1d021234);
}

TEST(hex_end_record){
    THexFileInfo info = {0};
    CHECK_EQ(hex(&info, ":00000001FF", NULL, NULL), THEX_EOF);
}

TEST(hex_errors){
    THexFileInfo info = {0x1d000000};
    CHECK_EQ(hex(&info, "", NULL, NULL), THEX_INCOMPATIBLE_STRING);
    CHECK_EQ(hex(&info, "00000001FF", NULL, NULL), THEX_INCOMPATIBLE_STRING);
    CHECK_EQ(hex(&info, ":00000001FE", NULL, NULL), THEX_CHKSM_ERROR);
    CHECK_EQ(hex(&info, ":0000001FF", NULL, NULL), THEX_CHKSM_ERROR);           //odd number of digits
    CHECK_EQ(hex(&info, ":0000000100", NULL, NULL), THEX_CHKSM_ERROR);
    CHECK_EQ(hex(&info, ":0000000G1FF", NULL, NULL), THEX_CHKSM_ERROR);
    CHECK_EQ(hex(&info, ":00", NULL, NULL), THEX_CHKSM_ERROR);
    CHECK_EQ(hex(&info, ":0500000001020304F1", NULL, NULL), THEX_INCOMPATIBLE_STRING);  //shorter than its count says
    CHECK_EQ(hex(&info, ":020000021000EC", NULL, NULL), THEX_INCOMPATIBLE_STRING);      //segment address
}

TEST(hex_longest_record){
    THexFileInfo info = {0x1d000000};
    uint8_t data[THEX_MAX_DATA];
    uint32_t length;
    char line[200] = ":40000000";
    for(int i = 0; i < 64; i++) strcat(line, "00");
    strcat(line, "C0");
    CHECK_EQ(hex(&info, line, &length, data), 0x1d000000);
    CHECK_EQ(length, 64);
    strcpy(line, ":41000000");
    for(int i = 0; i < 65; i++) strcat(line, "00");
    strcat(line, "BF");
    CHECK_EQ(hex(&info, line, &length, data), THEX_INCOMPATIBLE_STRING);
}

TEST(hex_valid_addresses){
    CHECK(!THEX_isAddressValid(0));
    CHECK(!THEX_isAddressValid(0x1cffffff));
    CHECK(THEX_isAddressValid(0x1d000000));             //program flash with the exception memory at its end
    CHECK(THEX_isAddressValid(0x1d03ffff));
    CHECK(!THEX_isAddressValid(0x1d040000));
    CHECK(THEX_isAddressValid(0x1fc00000));             //boot flash
    CHECK(THEX_isAddressValid(0x1fc00bf0));             //configuration words
    CHECK(THEX_isAddressValid(0x1fc00bff));
    CHECK(!THEX_isAddressValid(0x1fc00c00));
}

//------------------------------------------------------------------------------------------------------------------- ini
static char iniLog[2000];
static int iniHandler(void * user, const char * section, const char * name, const char * value){
    sprintf(iniLog + strlen(iniLog), "[%s]%s=%s;", section, name, value);
    return strcmp(name, "refused") != 0;
}
static int parse(const char * text){
    fs_addText("/x.ini", text);
    int result = ini_parse("/x.ini", iniHandler, NULL);
    CHECK_EQ(fs_openFiles(), 0);
    CHECK_EQ(heap_blocks(), 0);
    return result;
}

TEST(ini_sections_names_and_values){
    CHECK_EQ(parse("a=1\r\n[one]\r\n  b : two words \r\n[two]\nc= x=y\n\nd=\n"), 0);
    CHECK_STR(iniLog, "[]a=1;[one]b=two words;[two]c=x=y;[two]d=;");
}
TEST(ini_comments){
    CHECK_EQ(parse("; one\r\n# two\r\n[s] ; three\r\na = 1 ; four\r\nb = 1;2\r\n"), 0);
    CHECK_STR(iniLog, "[s]a=1;[s]b=1;2;");
}
TEST(ini_byte_order_mark){
    CHECK_EQ(parse("\xef\xbb\xbf[s]\na=1\n"), 0);
    CHECK_STR(iniLog, "[s]a=1;");
}
//an indented line continues the value above it, so entries must not be indented
TEST(ini_indented_line_is_a_continuation){
    CHECK_EQ(parse("[s]\na=1\n b=2\n"), 0);
    CHECK_STR(iniLog, "[s]a=1;[s]a=b=2;");
}
TEST(ini_returns_the_first_wrong_line_and_goes_on){
    CHECK_EQ(parse("[s]\na=1\nnonsense\n[open\nb=2\n"), 3);
    CHECK_STR(iniLog, "[s]a=1;[s]b=2;");
}
TEST(ini_handler_can_refuse){ CHECK_EQ(parse("a=1\nrefused=1\n"), 2); }
TEST(ini_missing_file){ CHECK_EQ(ini_parse("/no.ini", iniHandler, NULL), -1); }
TEST(ini_without_memory){
    fs_addText("/x.ini", "a=1");
    heap_failAfter(1);                                  //the file, but not the line buffer
    CHECK_EQ(ini_parse("/x.ini", iniHandler, NULL), -2);
    CHECK_EQ(heap_blocks(), 0);
}

//-------------------------------------------------------------------------------------------------------------- terminal
static TERMINAL_HANDLE * terminal;
static char arguments[1000];
static unsigned calls;

static uint8_t showArguments(TERMINAL_HANDLE * handle, uint8_t count, char ** args){
    calls++;
    arguments[0] = 0;
    for(int i = 0; i < count; i++) sprintf(arguments + strlen(arguments), "<%s>", args[i]);
    return TERM_CMD_EXIT_SUCCESS;
}
static void openTerminal(void){
    heap_fill = 0;                                      //the heap after a reset
    terminal = TERM_createNewHandle(SERIAL_termPrint, NULL, 1, &TERM_defaultList, NULL, "root");
    heap_fill = 0xa5;
    TERM_addCommand(showArguments, "args", "", 0, &TERM_defaultList);
    TERM_addCommand(showArguments, "argsLonger", "", 0, &TERM_defaultList);
    uart_clearText();
}
static void type(const char * text){ TERM_processBuffer((uint8_t *) text, strlen(text), terminal); }
static void checkArguments(const char * line, const char * expected){
    calls = 0;
    type(line);
    type("\r");
    CHECK_EQ(calls, 1);
    CHECK_STR(arguments, expected);
}

TEST(terminal_arguments){
    openTerminal();
    checkArguments("args", "");
    checkArguments("args one two", "<one><two>");
    checkArguments("args  one   two  ", "<one><two>");
    checkArguments("args \"one two\" three", "<one two><three>");
    checkArguments("args \"\"", "<>");
    checkArguments("argsLonger -x", "<-x>");
}

TEST(terminal_unknown_commands){
    openTerminal();
    type("arg\r");
    type("ARGS\r");
    CHECK_EQ(calls, 0);
    CHECK_CONTAINS(uart_text, "\"arg\" is not a valid command");
}

//TERM_startTaskPerCommand has to stay off: the RAM isn't enough for a task per command
TEST(terminal_commands_run_inline){
#ifdef TERM_startTaskPerCommand
    FAIL("TERM_startTaskPerCommand is on");
#endif
    openTerminal();
    unsigned blocks = heap_blocks();
    type("args 1 2\r");
    CHECK_EQ(calls, 1);
    CHECK(!task_exists("args"));
    CHECK_EQ(heap_blocks(), blocks + 1);                //the history entry
}

TEST(terminal_line_editing){
    openTerminal();
    checkArguments("args abx\x7f\x7f" "c", "<ac>");
    checkArguments("args ac\x1b[Db", "<abc>");
    checkArguments("args xabc\x1b[D\x1b[D\x1b[D\x7f", "<abc>");
    checkArguments("rgs 1\x1b[Ha\x1b[F2", "<12>");
    calls = 0;
    type("args 1\x03\r");                               //Ctrl-C discards the line
    CHECK_EQ(calls, 0);
}

TEST(terminal_history){
    openTerminal();
    type("args 1\rargs 2\r");
    checkArguments("\x1b[A", "<2>");
    checkArguments("\x1b[A\x1b[A\x1b[A", "<1>");
}

TEST(terminal_history_is_limited){
    openTerminal();
    for(int i = 0; i < TERM_HISTORYSIZE; i++) type("args 1\r");
    unsigned blocks = heap_blocks();
    for(int i = 0; i < 100; i++) type("args 1\r");
    CHECK_EQ(heap_blocks(), blocks);
}

TEST(terminal_full_line){
    char line[300];
    openTerminal();
    memset(line, 'x', 200);
    memcpy(line, "args ", 5);
    line[200] = 0;
    type(line);
    type("\r");
    CHECK_EQ(calls, 1);
    CHECK_EQ(strlen(arguments), TERM_INPUTBUFFER_SIZE - 1 - 5 + 2);
}

TEST(terminal_file_commands){
    openTerminal();
    fs_addDir("/fw");
    fs_addText("/fw/a.txt", "first\nsecond\n");
    type("cd fw\rcat a.txt\r");
    CHECK_CONTAINS(uart_text, "first\nsecond\n");
    uart_clearText();
    type("ls\r");
    CHECK_CONTAINS(uart_text, "13 a.txt");
    type("mkdir sub\r");
    CHECK(fs_exists("/fw/sub"));
    type("cat a.txt a.txt > two.txt\r");
    CHECK_STR(fs_content("/fw/two.txt"), "first\nsecond\nfirst\nsecond\n");
    type("cd ..\r");
    CHECK_STR(terminal->cwdPath, "/");
    CHECK_EQ(fs_openFiles(), 0);
}

XFAIL_TTERM(terminal_input_buffer_starts_empty, "TERM_createNewHandle (TTerm.c) doesn't clear inputBuffer: on a used heap the "
      "first line is mixed with old memory. Fibernet's terminal is created on the zeroed heap after a reset"){
    openTerminal();
    terminal = TERM_createNewHandle(SERIAL_termPrint, NULL, 1, &TERM_defaultList, NULL, "root");
    checkArguments("args 1", "<1>");
}

XFAIL_TTERM(terminal_long_escape_sequence, "TERM_processBuffer (TTerm.c) writes a sequence without a letter past escSeqBuff[16] "
      "into the rest of the terminal handle"){
    openTerminal();
    type("args 1");
    type("\x1b[0000000000000000000000000000");
    CHECK_EQ(terminal->currBufferPosition, 6);
    CHECK_EQ(terminal->currBufferLength, 6);
}

XFAIL_TTERM(terminal_unclosed_quote_is_an_error, "TERM_countArgs (TTerm.c) lacks the return in front of "
      "TERM_ARGS_ERROR_STRING_LITERAL: the command runs without the argument"){
    openTerminal();
    type("args \"one two\r");
    CHECK_EQ(calls, 0);
}

//COMMS_init() adds the command
XFAIL_TTERM(terminal_echo_prints_percent_signs, "CMD_echo (TTerm_cwd.c) uses its text as the format string when it writes to a "
      "file: \"echo %s > file\" reads a wild pointer"){
    openTerminal();
    TERM_addCommand(CMD_echo, "echo", "", 0, &TERM_defaultList);
    type("echo 100%% > f.txt\r");
    CHECK_STR(fs_content("/f.txt"), "100%%");
    CHECK_CONTAINS(uart_text + strlen("echo 100%% > f.txt"), "100%%");
}

XFAIL_TTERM(terminal_cat_syntax_error, "CMD_cat (TTerm_cwd.c) goes on after \"Syntax error\" with a freed buffer and an unset mode"){
    openTerminal();
    fs_addText("/a", "1");
    type("cat a a a\r");
    CHECK_CONTAINS(uart_text, "Syntax error");
}

XFAIL_UTILH(terminal_test_config_key, "CONFIG_getKey (utilH's util.c) expects a length from f_gets(), FatFs returns a pointer: "
      "\"test -c key\" hangs the terminal task if /config.cfg exists"){
    openTerminal();
    fs_addText("/config.cfg", "key = value\n");
    type("test -c key\r");
    CHECK_CONTAINS(uart_text, "key found with value=\"value\"");
}

//---------------------------------------------------------------------------------------------------------------- utilH
static int32_t fixed(const char * text, int32_t exponent){
    char copy[50] = " ";                                //atoiFP() looks at the character in front of the number
    strcat(copy, text);
    return atoiFP(copy, 0, exponent, 1);
}

TEST(atoiFP_values){
    CHECK_EQ(fixed("0", 0), 0);
    CHECK_EQ(fixed("1234", 0), 1234);
    CHECK_EQ(fixed("-17", 0), -17);
    CHECK_EQ(fixed("+5", 0), 5);
    CHECK_EQ(fixed("1.5", 3), 1500);
    CHECK_EQ(fixed("1.23456", 3), 1234);
    CHECK_EQ(fixed("2k", 0), 2000);
    CHECK_EQ(fixed("4u7", 9), 4700);
    CHECK_EQ(fixed("4.7u", 9), 4700);
    CHECK_EQ(fixed("3e2", 0), 300);
    CHECK_EQ(fixed("25e-1", 1), 25);
    CHECK_EQ(fixed("12V", 0), 12);
    CHECK_EQ(fixed("text", 0), 0);
    CHECK_EQ(fixed("", 0), 0);
}
TEST(atoiFP_too_large_is_zero){
    CHECK_EQ(fixed("3000000000", 0), 0);
    CHECK_EQ(fixed("20000000000", 0), 0);
    CHECK_EQ(fixed("1M", 6), 0);
}

//The build has to keep the system headers' LITTLE_ENDIAN macros away from utilH's enum (ModulesGlue/utilH_build.c).
//In utilH as committed the names are swapped: its LITTLE_ENDIAN (0) reads the high byte first. The fix (not committed
//in the library yet) puts them right; both states are checked. Nothing in the Fibernet uses the functions
TEST(byte_order_helpers){
    enum{ UTILH_LITTLE = 0, UTILH_BIG = 1 };
    int lowByteFirst = UTILH_FIXED ? UTILH_LITTLE : UTILH_BIG, highByteFirst = UTILH_FIXED ? UTILH_BIG : UTILH_LITTLE;
    uint8_t data[4] = {0, 0x12, 0x34, 0};
    CHECK_EQ(get16BitWord(data, 1, highByteFirst), 0x1234);
    CHECK_EQ(get16BitWord(data, 1, lowByteFirst), 0x3412);
    set16BitWord(data, 1, highByteFirst, 0xabcd);
    CHECK_MEM(data, "\x00\xab\xcd\x00", 4);
    set16BitWord(data, 1, lowByteFirst, 0xabcd);
    CHECK_MEM(data, "\x00\xcd\xab\x00", 4);
}

//bit 0 of a byte: read as 0 by the library as committed ("> 1")
TEST(bit_helpers){
    uint8_t data[2] = {0x01, 0x83};
    CHECK_EQ(getBit(data, 0), UTILH_FIXED ? 1 : 0);
    CHECK_EQ(getBit(data, 1), 0);
    CHECK_EQ(getBit(data, 8), UTILH_FIXED ? 1 : 0);
    CHECK_EQ(getBit(data, 9), 1);
    CHECK_EQ(getBit(data, 15), 1);
    setBit(data, 3, 1);
    setBit(data, 15, 0);
    CHECK_MEM(data, "\x09\x03", 2);
}

//TTerm's letter helpers: as committed they miss the ends of the alphabet ('z' as letter, 'A' and 'Z' to lower case)
TEST(letter_helpers){
    CHECK(isACIILetter('a') && isACIILetter('y') && isACIILetter('A') && isACIILetter('Z') && isACIILetter('~'));
    CHECK(!isACIILetter('0') && !isACIILetter('[') && !isACIILetter(';') && !isACIILetter('{'));
    CHECK_EQ(isACIILetter('z') != 0, TTERM_FIXED);
    CHECK_EQ(toLowerCase('B'), 'b');
    CHECK_EQ(toLowerCase('Y'), 'y');
    CHECK_EQ(toLowerCase('b'), 'b');
    CHECK_EQ(toLowerCase('1'), '1');
    CHECK_EQ(toLowerCase('A'), TTERM_FIXED ? 'a' : 'A');
    CHECK_EQ(toLowerCase('Z'), TTERM_FIXED ? 'z' : 'Z');
}

//--------------------------------------------------------------------------------------------------------------- System.c
TEST(cpu_load_in_tenths_of_a_percent){
    TaskStatus_t tasks[3] = {{.pcTaskName = "Term", .ulRunTimeCounter = 1000}, {.pcTaskName = "IDLE", .ulRunTimeCounter = 750000}, {.pcTaskName = "x"}};
    CHECK_EQ(SYS_getCPULoadFine(tasks, 3, 1000000), 250);
    CHECK_EQ(SYS_getCPULoadFine(tasks, 1, 1000000), 0xffffffff);
}
TEST(task_state_names){
    CHECK_STR(SYS_getTaskStateString(eRunning), "running");
    CHECK_STR(SYS_getTaskStateString(eDeleted), "deleted");
    CHECK_STR(SYS_getTaskStateString(77), "invalid");
}

//----------------------------------------------------------------------------------------------------------- top's load
//in 1/1000 of the total run time; the total is below 1000 counts for a moment after the run time counter wrapped
TEST(load_of_a_task){
    CHECK_EQ(SYS_runTimeToLoad(250000, 1000000), 250);
    CHECK_EQ(SYS_runTimeToLoad(1000000, 1000000), 1000);
    CHECK_EQ(SYS_runTimeToLoad(5, 999), 0);
    CHECK_EQ(SYS_runTimeToLoad(5, 0), 0);
}
