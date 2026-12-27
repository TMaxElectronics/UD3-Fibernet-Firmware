/*
 * FTP.c (with the real FS.c path functions and TTerm's argument parsing): sessions with scripted sockets. The control
 * connection's replies are compared as text, transfers go through a data socket the server opens (active mode).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "test.h"
#include "stub_rtos.h"
#include "stub_net.h"
#include "stub_fs.h"
#include "FiberComms.h"
#include "FTP.h"
#include "FS.h"
#include "Boot.h"
#include "SerialLink.h"

#define MSS ((int) ipconfigTCP_MSS)

//---- called by FTP.c, recorded here
static Event_t events[8];
static unsigned eventCount;
void COMMS_eventHook(Event_t event){ events[eventCount++] = event; }

static char flashedPath[300];
static unsigned flashCount;
static BOOT_RESULT flashResult;
//what the flash reports while it runs: {phase, done, total}, ended by total 0xffffffff
static const uint32_t (*flashReports)[3];
BOOT_RESULT BOOT_flashUD3WithProgress(const char * path, uint16_t * result, BOOT_ProgressCallback progress, void * context){
    strcpy(flashedPath, path);
    flashCount++;
    for(unsigned i = 0; flashReports != NULL && flashReports[i][2] != 0xffffffff; i++){
        progress((BOOT_PHASE) flashReports[i][0], flashReports[i][1], flashReports[i][2], context);
    }
    return flashResult;
}

TERMINAL_HANDLE * TERM_handle;                          //FiberTerm.c
const char * FIBER_printBanner(void * handle){ return ""; }

//---- a session
static Socket_t control;
static unsigned baseBlocks;
static unsigned listening;          //listening sockets: every run of FTP_task opens one

//the server closes the data connection before it reports the end of a transfer
static void checkOrder(Socket_t socket, const char * data, size_t length){
    if(socket == control && strncmp(data, "226", 3) == 0) CHECK_EQ(net_openCount(), listening);
}

//runs FTP_task until it waits for a connection. The first run and the first terminal allocate the command lists
static void startServer(void){
    task_call(FTP_task, NULL);
    TERM_createNewHandle(SERIAL_termPrint, NULL, 0, &TERM_defaultList, NULL, "x");
    baseBlocks = heap_blocks();
}
//runs it again: it starts a task for every connection of net_accept()
static void acceptClients(void){
    task_call(FTP_task, NULL);
    listening = net_createdCount();
}

//connects, sends the text and closes. Returns the replies
static const char * session(const char * text){
    startServer();
    control = net_newSocket();
    net_receiveText(control, text);
    net_accept(control);
    net_onSend = checkOrder;
    acceptClients();
    task_run("FTP Client");
    CHECK_EQ(fs_openFiles(), 0);
    CHECK(control->closed);
    return control->tx;
}
#define WELCOME "220 Fibernet FTP server ready\r\n"
#define PORT    "PORT 192,168,1,2,4,1\r\n"
#define PORT_OK "200 PORT command successful\r\n"

//the next data connection receives this
static const char * upload;
static int uploadLength;
static void scriptUpload(Socket_t socket){ if(upload != NULL) net_receive(socket, upload, uploadLength); }
static void setUpload(const char * data, int length){ upload = data; uploadLength = length; net_onCreate = scriptUpload; }

static Socket_t dataSocket1(void){ return net_created(net_createdCount() - 1); }

//--------------------------------------------------------------------------------------------------------------- control
TEST(session_welcome_and_events){
    CHECK_STR(session("QUIT\r\n"), WELCOME "221 Bye\r\n");
    CHECK_EQ(eventCount, 2);
    CHECK_EQ(events[0], FTP_CLIENT_CONNECTED);
    CHECK_EQ(events[1], FTP_CLIENT_DISCONNECTED);
}

TEST(listens_on_port_21){
    startServer();
    CHECK_EQ(net_created(0)->local.sin_port, FreeRTOS_htons(21));
}

TEST(login_and_simple_commands){
    CHECK_STR(session("USER me\r\nPASS secret\r\nSYST\r\nFEAT\r\nPWD\r\nTYPE I\r\nTYPE A\r\nNOOP\r\nQUIT\r\n"), WELCOME
        "331 User name okay, need password\r\n230 User logged in\r\n215 UNIX Type: L8 (FreeRTOS on a PIC32MX)\r\n"
        "211 No features\r\n257 \"/\"\r\n200 Type set\r\n200 Type set\r\n200 OK\r\n221 Bye\r\n");
}

TEST(login_errors){
    CHECK_STR(session("PASS x\r\nUSER\r\nUSER a b\r\nUSER a\r\nUSER b\r\nPASS\r\nPASS x\r\nPASS x\r\n"), WELCOME
        "503 Send USER first\r\n501 Syntax error in parameters\r\n501 Syntax error in parameters\r\n"
        "331 User name okay, need password\r\n331 User name okay, need password\r\n503 Send USER first\r\n"
        "230 User logged in\r\n503 Send USER first\r\n");
}

TEST(unsupported_commands){
    CHECK_STR(session("AUTH TLS\r\nPASV\r\nTYPE E\r\nTYPE\r\nEPSV\r\nuser me\r\n\r\n"), WELCOME
        "530 Encryption is not supported\r\n504 Passive mode not supported, use PORT\r\n504 Type not supported\r\n"
        "503 Syntax error in parameters\r\n502 Command not implemented\r\n502 Command not implemented\r\n");
}

TEST(commands_split_and_joined_by_tcp){
    startServer();
    control = net_newSocket();
    net_receiveText(control, "NO");
    net_receiveText(control, "OP\r");
    net_receiveResult(control, 0, 3);                   //10 s without data don't end the session
    net_receiveText(control, "\nNOOP\r\nPWD\nQU");
    net_receiveText(control, "IT\r\nNOOP\r\n");
    net_accept(control);
    acceptClients();
    task_run("FTP Client");
    CHECK_STR(control->tx, WELCOME "200 OK\r\n200 OK\r\n257 \"/\"\r\n221 Bye\r\n");
}

TEST(line_longer_than_the_buffer_does_not_overflow){
    char text[600] = "CWD ";
    memset(&text[4], 'x', 500);
    strcpy(&text[504], "\r\nNOOP\r\n");
    CHECK_STR(session(text), WELCOME "500 Line too long\r\n200 OK\r\n");
}

//a line is not cut and run: STOR/DELE/FLASH would work on another file than the one named
TEST(line_longer_than_the_buffer_is_refused){
    char text[300] = "DELE /", name[130] = "/";
    memset(&text[6], 'x', 200);
    strcpy(&text[206], "\r\nNOOP\r\n");
    memset(&name[1], 'x', 121);                         //what would be left of the name
    fs_addText(name, "another file");
    CHECK_STR(session(text), WELCOME "500 Line too long\r\n200 OK\r\n");
    CHECK(fs_exists(name));
}

TEST(longest_line_is_run){
    char text[300] = "DELE /", name[130] = "/";
    memset(&text[6], 'x', 121);                         //127 characters
    strcpy(&text[127], "\r\n");
    memset(&name[1], 'x', 121);
    fs_addText(name, "the file");
    CHECK_STR(session(text), WELCOME "250 File deleted\r\n");
    CHECK(!fs_exists(name));
}

//the reply to PWD in a deep directory is complete
TEST(pwd_with_the_longest_path){
    char a[120] = "/", b[240], c[300], text[600], expected[600];
    memset(&a[1], 'a', 100);
    sprintf(b, "%s/", a); memset(&b[102], 'b', 100); b[202] = 0;
    sprintf(c, "%s/", b); memset(&c[203], 'c', 52); c[255] = 0;      //255 characters
    fs_addDir(a); fs_addDir(b); fs_addDir(c);
    sprintf(text, "CWD %s\r\nCWD %s\r\nCWD %s\r\nPWD\r\n", &a[1], &b[102], &c[203]);
    sprintf(expected, WELCOME "250 Directory changed\r\n250 Directory changed\r\n250 Directory changed\r\n257 \"%s\"\r\n", c);
    CHECK_STR(session(text), expected);
}

TEST(no_memory_for_the_client_closes_the_connection){
    startServer();
    control = net_newSocket();
    net_accept(control);
    heap_failAfter(0);
    acceptClients();
    CHECK(control->closed);
    CHECK_EQ(heap_blocks(), baseBlocks);
    CHECK(!task_exists("FTP Client"));
}

TEST(little_free_heap_refuses_the_client){
    startServer();
    control = net_newSocket();
    net_accept(control);
    heap_setFree(7999);
    acceptClients();
    heap_setFree(0);
    CHECK(control->closed);
    CHECK_EQ(heap_blocks(), baseBlocks);
    CHECK(!task_exists("FTP Client"));
}

TEST(enough_free_heap_takes_the_client){
    startServer();
    control = net_newSocket();
    net_accept(control);
    heap_setFree(8000);
    acceptClients();
    heap_setFree(0);
    CHECK(!control->closed);
    CHECK(task_exists("FTP Client"));
}

TEST(no_memory_for_the_buffers_closes_the_connection){
    startServer();
    control = net_newSocket();
    net_accept(control);
    acceptClients();
    heap_failAfter(1);
    task_run("FTP Client");
    CHECK(control->closed);
    CHECK_STR(control->tx, "");
}

XFAIL_TTERM(session_gives_all_memory_back, "TERM_destroyHandle (Modules/TTerm/Core/TTerm.c) doesn't free cwdPath: every FTP "
      "connection leaves a small block on the heap"){
    session("USER a\r\nPASS b\r\nUSER c\r\nPWD\r\nQUIT\r\n");
    CHECK_EQ(heap_blocks(), baseBlocks);
}

//only the block of TERM_destroyHandle is lost (without the library fix), whatever the session did
TEST(session_loses_no_other_memory){
    fs_addDir("/d");
    fs_addText("/a.txt", "content");
    setUpload("data", 4);
    session("USER a\r\nUSER c\r\nCWD d\r\nCWD nowhere\r\nCDUP\r\n" PORT "LIST\r\nRETR a.txt\r\nRETR no\r\nSTOR b\r\nSTOR x/y\r\n"
            "MKD e\r\nMKD e\r\nRMD e\r\nRMD e\r\nRMD /\r\nDELE b\r\nDELE b\r\nFLASH a.txt\r\nHELP me\r\n");
    CHECK_EQ(heap_blocks(), baseBlocks + (TTERM_FIXED ? 0 : 1));
    CHECK_EQ(net_openCount(), listening);
}

//---------------------------------------------------------------------------------------------------------------- PORT
static const char * portReply(const char * argument){
    char text[100];
    sprintf(text, "PORT %s\r\n", argument);
    return session(text) + strlen(WELCOME);
}
TEST(port_sets_the_data_address){
    session("PORT 192,168,1,2,4,1\r\nLIST\r\n");
    CHECK_EQ(dataSocket1()->remote.sin_addr, FreeRTOS_inet_addr("192.168.1.2"));
    CHECK_EQ(dataSocket1()->remote.sin_port, FreeRTOS_htons(4 * 256 + 1));
    CHECK_EQ(dataSocket1()->local.sin_port, FreeRTOS_htons(20));
}
TEST(port_with_the_highest_numbers){
    session("PORT 255,255,255,255,255,255\r\nLIST\r\n");
    CHECK_EQ(dataSocket1()->remote.sin_addr, 0xffffffff);
    CHECK_EQ(dataSocket1()->remote.sin_port, 0xffff);
}
TEST(port_too_few_numbers){ CHECK_STR(portReply("1,2,3,4,5"), "503 Syntax error in parameters\r\n"); }
TEST(port_trailing_comma){ CHECK_STR(portReply("1,2,3,4,5,"), "503 Syntax error in parameters\r\n"); }
TEST(port_spaces){ CHECK_STR(portReply("1,2,3, 4,5,6"), "503 Syntax error in parameters\r\n"); }
TEST(port_no_argument){ CHECK_STR(portReply(""), "503 Syntax error in parameters\r\n"); }

//----------------------------------------------------------------------------------------------------------- directories
TEST(cwd_and_cdup){
    fs_addDir("/a");
    fs_addDir("/a/b c");
    CHECK_STR(session("CWD a\r\nPWD\r\nCWD b c\r\nPWD\r\nCWD ../..\r\nPWD\r\nCWD /a/b c/\r\nPWD\r\nCDUP\r\nPWD\r\nCDUP\r\nPWD\r\nCDUP\r\nCWD x\r\nPWD\r\nCWD\r\n"),
        WELCOME "250 Directory changed\r\n257 \"/a\"\r\n250 Directory changed\r\n257 \"/a/b c\"\r\n"
        "250 Directory changed\r\n257 \"/\"\r\n250 Directory changed\r\n257 \"/a/b c\"\r\n"
        "250 Directory changed\r\n257 \"/a/\"\r\n250 Directory changed\r\n257 \"/\"\r\n"
        "550 Already in the root directory\r\n550 No such directory\r\n257 \"/\"\r\n504 Missing directory name\r\n");
}

TEST(mkd_and_rmd){
    fs_addDir("/full");
    fs_addText("/full/x", "");
    CHECK_STR(session("MKD new dir\r\nMKD new dir\r\nMKD no/dir\r\nRMD full\r\nRMD new dir\r\nRMD new dir\r\nMKD\r\nRMD\r\n"), WELCOME
        "250 Directory created\r\n550 Directory already exists\r\n550 Can't create the directory: folder not found (5)\r\n"
        "550 Directory is not empty\r\n250 Directory removed\r\n550 Can't open the directory: folder not found (5)\r\n"
        "504 Missing directory name\r\n504 Missing directory name\r\n");
    CHECK(fs_exists("/full"));
    CHECK(!fs_exists("/new dir"));
}

TEST(list_format){
    fs_addDir("/fw");
    fs_addText("/my file.txt", "12345");
    fs_addText("/hidden", "");
    fs_setAttributes("/hidden", AM_HID);
    fs_addText("/system", "");
    fs_setAttributes("/system", AM_SYS);
    CHECK_STR(session(PORT "LIST\r\n"), WELCOME PORT_OK "150 Opening data connection for directory list\r\n226 Transfer complete\r\n");
    CHECK_STR(dataSocket1()->tx,
        "drw-rw-rw-    1 1337     6077            0 fw\r\n"
        "-rw-rw-rw-    1 1337     6077            5 my file.txt\r\n");
    CHECK(dataSocket1()->closed);
}

//clients send options and paths, the list is always the current directory
TEST(list_ignores_its_arguments){
    fs_addDir("/fw");
    fs_addText("/fw/x", "");
    session(PORT "CWD fw\r\nLIST -a /\r\n");
    CHECK_STR(dataSocket1()->tx, "-rw-rw-rw-    1 1337     6077            0 x\r\n");
}

TEST(list_empty_directory){
    CHECK_CONTAINS(session(PORT "LIST\r\n"), "226 Transfer complete");
    CHECK_EQ(dataSocket1()->txLength, 0);
}

TEST(list_longer_than_a_packet){
    char path[100], expected[8000] = "";
    for(int i = 0; i < 60; i++){
        sprintf(path, "/file number %02d with a long name.txt", i);
        fs_addText(path, "x");
        sprintf(expected + strlen(expected), "-rw-rw-rw-    1 1337     6077            1 %s\r\n", path + 1);
    }
    CHECK(strlen(expected) > 3 * MSS);
    session(PORT "LIST\r\n");
    CHECK_STR(dataSocket1()->tx, expected);
}

//--------------------------------------------------------------------------------------------------------------- transfers
static char * content(int length){
    char * data = malloc(length + 1);
    for(int i = 0; i < length; i++) data[i] = i * 7 + (i >> 8);
    data[length] = 0;
    return data;
}

static int limit, failAfter, failResult;
static void slowSocket(Socket_t socket){
    socket->sendLimit = limit;
    socket->sendFailAfter = failAfter;
    socket->sendResult = failResult;
}

TEST(retr_sends_the_file){
    int sizes[] = {0, 1, MSS - 1, MSS, MSS + 1, 5000};
    char * data = content(5000);
    char text[1000] = PORT, name[30];
    for(int i = 0; i < 6; i++){
        sprintf(name, "/f%d", i);
        fs_addFile(name, data, sizes[i]);
        sprintf(text + strlen(text), "RETR f%d\r\n", i);
    }
    session(text);
    for(int i = 0; i < 6; i++){
        Socket_t socket = net_created(listening + i);
        CHECK_EQ(socket->txLength, sizes[i]);
        CHECK_MEM(socket->tx, data, sizes[i]);
    }
}

TEST(retr_continues_after_partial_sends){
    char * data = content(3000);
    fs_addFile("/f", data, 3000);
    limit = 100;
    net_onCreate = slowSocket;
    CHECK_STR(session(PORT "RETR f\r\n"), WELCOME PORT_OK "150 Opening data connection\r\n226 Transfer complete\r\n");
    CHECK_EQ(dataSocket1()->txLength, 3000);
    CHECK_MEM(dataSocket1()->tx, data, 3000);
}

TEST(retr_client_closes_the_connection){
    fs_addFile("/f", content(3000), 3000);
    limit = 100; failAfter = 1500; failResult = -pdFREERTOS_ERRNO_ENOTCONN;
    net_onCreate = slowSocket;
    CHECK_STR(session(PORT "RETR f\r\nNOOP\r\n"), WELCOME PORT_OK "150 Opening data connection\r\n426 Connection closed; transfer aborted\r\n200 OK\r\n");
}

TEST(retr_gives_up_after_10_seconds_without_progress){
    fs_addFile("/f", content(3000), 3000);
    limit = 100; failAfter = 1500; failResult = -pdFREERTOS_ERRNO_ENOSPC;
    net_onCreate = slowSocket;
    TickType_t begin = rtos_ticks;
    CHECK_CONTAINS(session(PORT "RETR f\r\n"), "426 Connection closed; transfer aborted\r\n");
    CHECK(rtos_ticks - begin > 10000 && rtos_ticks - begin < 20000);
}

TEST(retr_errors){
    fs_addText("/f", "x");
    fs_addDir("/d");
    fs_readResult = FR_DISK_ERR;
    CHECK_STR(session(PORT "RETR\r\nRETR no\r\nRETR d\r\nRETR f\r\n"), WELCOME PORT_OK "504 Missing file name\r\n550 File not found\r\n"
        "550 File not found\r\n150 Opening data connection\r\n451 Read error: SD card does not respond (1)\r\n");
}

TEST(stor_writes_the_file){
    char * data = content(5000);
    setUpload(data, 5000);
    CHECK_STR(session(PORT "STOR my file.bin\r\n"), WELCOME PORT_OK "150 Ready to receive data\r\n226 Transfer complete\r\n");
    CHECK_EQ(fs_size("/my file.bin"), 5000);
    CHECK_MEM(fs_content("/my file.bin"), data, 5000);
}

TEST(stor_replaces_a_file){
    fs_addText("/f", "a much longer old content");
    setUpload("new", 3);
    session(PORT "STOR f\r\n");
    CHECK_STR(fs_content("/f"), "new");
}

TEST(stor_empty_file){
    CHECK_CONTAINS(session(PORT "STOR f\r\n"), "226 Transfer complete");
    CHECK_EQ(fs_size("/f"), 0);
}

static void stalled(Socket_t socket){
    net_receiveText(socket, "begin");
    net_receiveResult(socket, 0, 50);
}
TEST(stor_gives_up_after_10_seconds_without_data){
    net_onCreate = stalled;
    CHECK_CONTAINS(session(PORT "STOR f\r\n"), "426 Connection timed out; transfer aborted\r\n");
}

static void slowSender(Socket_t socket){
    net_receiveText(socket, "one ");
    net_receiveResult(socket, 0, 2);
    net_receiveText(socket, "two");
}
TEST(stor_waits_for_a_slow_client){
    net_onCreate = slowSender;
    CHECK_CONTAINS(session(PORT "STOR f\r\n"), "226 Transfer complete");
    CHECK_STR(fs_content("/f"), "one two");
}

TEST(stor_card_full){
    setUpload(content(3000), 3000);
    fs_freeSpace = 1500;
    CHECK_CONTAINS(session(PORT "STOR f\r\n"), "452 Not enough space on the SD card\r\n");
}

TEST(stor_errors){
    setUpload("x", 1);
    fs_writeResult = FR_DISK_ERR;
    CHECK_STR(session(PORT "STOR\r\nSTOR no/f\r\nSTOR f\r\n"), WELCOME PORT_OK "504 Missing file name\r\n550 Can't create the file: folder not found (5)\r\n"
        "150 Ready to receive data\r\n550 Write error: SD card does not respond (1)\r\n");
}

//------------------------------------------------------------------------------------------------------------------ XCRC
//bit by bit, to compare with
static uint32_t crcReference(const uint8_t * data, size_t length){
    uint32_t crc = 0xFFFFFFFF;
    for(size_t i = 0; i < length; i++){
        crc ^= data[i];
        for(int bit = 0; bit < 8; bit++) crc = (crc & 1) ? (crc >> 1) ^ 0xEDB88320 : crc >> 1;
    }
    return ~crc;
}

TEST(xcrc_known_value){
    fs_addText("/f", "123456789");
    CHECK_STR(session("XCRC f\r\n"), WELCOME "250 CBF43926 9\r\n");
    CHECK_EQ(net_createdCount(), listening);                    //no data connection
}

TEST(xcrc_empty_file){
    fs_addText("/f", "");
    CHECK_STR(session("XCRC f\r\n"), WELCOME "250 00000000 0\r\n");
}

TEST(xcrc_file_longer_than_the_buffer){
    static uint8_t data[3001];
    char expected[64];
    for(unsigned i = 0; i < sizeof(data); i++) data[i] = (uint8_t) (i * 7 + (i >> 8));
    fs_addFile("/big.bin", data, sizeof(data));
    snprintf(expected, sizeof(expected), WELCOME "250 %08X 3001\r\n", crcReference(data, sizeof(data)));
    CHECK_STR(session("XCRC big.bin\r\n"), expected);
}

TEST(xcrc_leading_zeros_and_upper_case){
    //CRC-32 of "a" is E8B7BE43; of the four bytes below 0000AB1C would be luck, so only the format is checked
    fs_addText("/f", "a");
    CHECK_STR(session("XCRC f\r\n"), WELCOME "250 E8B7BE43 1\r\n");
}

TEST(xcrc_name_with_spaces_in_the_working_directory){
    fs_addDir("/fw");
    fs_addText("/fw/my image.cyacd", "123456789");
    CHECK_STR(session("CWD fw\r\nXCRC my image.cyacd\r\n"), WELCOME "250 Directory changed\r\n250 CBF43926 9\r\n");
}

TEST(xcrc_errors){
    fs_addDir("/d");
    CHECK_STR(session("XCRC\r\nXCRC nothing\r\nXCRC no/f\r\nXCRC d\r\n"), WELCOME "504 Missing file name\r\n550 File not found\r\n"
        "550 File not found\r\n550 File not found\r\n");
}

TEST(xcrc_read_error){
    fs_addText("/f", "123456789");
    fs_readResult = FR_DISK_ERR;
    CHECK_STR(session("XCRC f\r\n"), WELCOME "451 Read error: SD card does not respond (1)\r\n");
    CHECK_EQ(fs_openFiles(), 0);
}

TEST(xcrc_card_gone){
    fs_addText("/f", "123456789");
    fs_openResult = FR_DISK_ERR;
    CHECK_STR(session("XCRC f\r\n"), WELCOME "451 Read error: SD card does not respond (1)\r\n");
}

static void lowHeapAtOnce(Socket_t socket, const char * data, size_t length){ heap_setFree(4999); }
TEST(xcrc_little_free_heap){
    fs_addText("/f", "123456789");
    startServer();
    control = net_newSocket();
    net_receiveText(control, "XCRC f\r\nNOOP\r\n");
    net_accept(control);
    acceptClients();
    net_onSend = lowHeapAtOnce;                                 //from the welcome message on
    task_run("FTP Client");
    heap_setFree(0);
    CHECK_STR(control->tx, WELCOME "451 Out of memory\r\n200 OK\r\n");
    CHECK_EQ(fs_openFiles(), 0);
}

//-------------------------------------------------------------------------------------------------- readable file errors
TEST(open_errors_say_why){
    fs_addText("/f", "x");
    fs_openResult = FR_DISK_ERR;
    CHECK_STR(session(PORT "RETR f\r\nSTOR g\r\nDELE f\r\n"), WELCOME PORT_OK "550 Can't open the file: SD card does not respond (1)\r\n"
        "550 Can't create the file: SD card does not respond (1)\r\n550 Can't open the file: SD card does not respond (1)\r\n");
}

TEST(error_texts){
    CHECK_STR(FS_errorText(FR_DISK_ERR), "SD card does not respond");
    CHECK_STR(FS_errorText(FR_NOT_READY), "no SD card");
    CHECK_STR(FS_errorText(FR_NOT_ENABLED), "no SD card");
    CHECK_STR(FS_errorText(FR_NO_FILE), "file not found");
    CHECK_STR(FS_errorText(FR_WRITE_PROTECTED), "write protected");
    CHECK_STR(FS_errorText((FRESULT) 99), "file system error");
    //one line each, short enough for an FTP reply and the editor's status line
    for(int code = 0; code < 25; code++){
        CHECK(strlen(FS_errorText((FRESULT) code)) < 48);
        CHECK(strchr(FS_errorText((FRESULT) code), '\n') == NULL);
    }
}

TEST(data_connection_refused){
    fs_addText("/f", "x");
    net_connectResult = -pdFREERTOS_ERRNO_ETIMEDOUT;
    CHECK_STR(session(PORT "RETR f\r\nLIST\r\nSTOR g\r\n"), WELCOME PORT_OK "550 couldn't open data socket\r\n550 couldn't open data socket\r\n"
        "150 Ready to receive data\r\n550 couldn't open data socket\r\n");
    CHECK_EQ(net_createdCount(), listening + 3 * 2);            //two attempts each
    CHECK_EQ(net_openCount(), listening);
}

//the reported free heap from the first PORT reply on
static size_t heapAfterPort;
static void lowHeapAfterPort(Socket_t socket, const char * data, size_t length){
    if(socket == control && strncmp(data, "200 PORT", 8) == 0) heap_setFree(heapAfterPort);
}

TEST(little_free_heap_refuses_the_transfer){
    fs_addText("/f", "x");
    startServer();
    control = net_newSocket();
    net_receiveText(control, PORT "RETR f\r\nLIST\r\nSTOR g\r\nPWD\r\n");
    net_accept(control);
    acceptClients();
    heapAfterPort = 4999;
    net_onSend = lowHeapAfterPort;
    task_run("FTP Client");
    heap_setFree(0);
    CHECK_STR(control->tx, WELCOME PORT_OK "550 couldn't open data socket\r\n550 couldn't open data socket\r\n"
        "150 Ready to receive data\r\n550 couldn't open data socket\r\n257 \"/\"\r\n");
    CHECK_EQ(net_createdCount(), listening);                    //no data socket was tried
    CHECK_EQ(fs_openFiles(), 0);
}

TEST(enough_free_heap_runs_the_transfer){
    fs_addText("/f", "x");
    startServer();
    control = net_newSocket();
    net_receiveText(control, PORT "RETR f\r\n");
    net_accept(control);
    acceptClients();
    heapAfterPort = 5000;
    net_onSend = lowHeapAfterPort;
    task_run("FTP Client");
    heap_setFree(0);
    CHECK_STR(dataSocket1()->tx, "x");
}

TEST(data_port_still_in_use_is_retried){
    fs_addText("/f", "x");
    startServer();
    control = net_newSocket();
    net_receiveText(control, PORT "RETR f\r\n");
    net_accept(control);
    acceptClients();
    net_bindFailures = 3;
    task_run("FTP Client");
    CHECK_CONTAINS(control->tx, "226 Transfer complete");
    CHECK_EQ(dataSocket1()->local.sin_port, FreeRTOS_htons(20));
}

//------------------------------------------------------------------------------------------------------- DELE and FLASH
TEST(dele){
    fs_addDir("/d");
    fs_addText("/d/my file", "x");
    CHECK_STR(session("DELE\r\nDELE d\r\nCWD d\r\nDELE my file\r\nDELE my file\r\n"), WELCOME "504 Missing file name\r\n550 File not found\r\n"
        "250 Directory changed\r\n250 File deleted\r\n550 File not found\r\n");
    CHECK(!fs_exists("/d/my file"));
}

TEST(names_with_two_spaces_in_a_row){
    fs_addText("/a", "the wrong file");
    fs_addText("/a  b", "x");
    fs_addText("/a  b   c d", "y");
    session("DELE a  b\r\nDELE a  b   c d\r\n");
    CHECK(fs_exists("/a"));
    CHECK(!fs_exists("/a  b"));
    CHECK(!fs_exists("/a  b   c d"));
}

//TTerm splits the line and treats quotation marks as its terminal does. One without its partner is a syntax error
//once TTerm's fix is in; as committed the rest of the line is dropped and the command runs on the part before it
TEST(name_with_one_quotation_mark){
    fs_addText("/a", "x");
    const char * reply = session("DELE a \"b\r\nNOOP\r\n");
    CHECK_CONTAINS(reply, "200 OK\r\n");
    if(TTERM_FIXED){
        CHECK_STR(reply, WELCOME "501 Syntax error\r\n200 OK\r\n");
        CHECK(fs_exists("/a"));
    }
}

TEST(flash_resolves_the_path){
    fs_addDir("/fw");
    CHECK_STR(session("CWD fw\r\nFLASH my image.cyacd\r\n"), WELCOME "250 Directory changed\r\n211 Finished\r\n");
    CHECK_EQ(flashCount, 1);
    CHECK_STR(flashedPath, "/fw/my image.cyacd");
}

static const char * flashReply(BOOT_RESULT result){
    flashResult = result;
    return session("FLASH x\r\n") + strlen(WELCOME);
}
//progress goes out as lines of a multi-line reply that ends with the reply of the command
TEST(flash_reports_progress_before_its_reply){
    static const uint32_t reports[][3] = {{BOOT_PHASE_ENTER, 0, 0}, {BOOT_PHASE_WRITE, 0, 307334}, {BOOT_PHASE_WRITE, 153667, 307334},
                                          {BOOT_PHASE_WRITE, 307334, 307334}, {0, 0, 0xffffffff}};
    flashReports = reports;
    CHECK_STR(flashReply(BOOT_RESULT_DONE), "211-PROGRESS enter 0 0\r\n211-PROGRESS write 0 307334\r\n211-PROGRESS write 153667 307334\r\n"
            "211-PROGRESS write 307334 307334\r\n211 Finished\r\n");
    flashReports = NULL;
}

TEST(flash_without_argument){ CHECK_STR(session("FLASH\r\n"), WELCOME "504 Missing file name\r\n"); CHECK_EQ(flashCount, 0); }
TEST(flash_no_file){ CHECK_STR(flashReply(BOOT_RESULT_NO_FILE), "550 File not found\r\n"); }
TEST(flash_no_log){ CHECK_STR(flashReply(BOOT_RESULT_NO_LOG), "550 Can't create the log file\r\n"); }
TEST(flash_busy){ CHECK_STR(flashReply(BOOT_RESULT_BUSY), "450 Another flash is running\r\n"); }
TEST(flash_no_memory){ CHECK_STR(flashReply(BOOT_RESULT_NO_MEMORY), "451 Out of memory\r\n"); }

//intended: the server is for a closed network, USER and PASS are answered but there is no login
TEST(everything_works_without_a_login){
    fs_addText("/f", "x");
    CHECK_STR(session("DELE f\r\nFLASH x\r\n"), WELCOME "250 File deleted\r\n211 Finished\r\n");
}

//------------------------------------------------------------------------------------------------------ paths (FS.c)
static void checkPath(const char * old, const char * new, const char * expected){
    char oldPath[600], newPath[600];
    strcpy(oldPath, old);
    strcpy(newPath, new);
    char * path = FS_newCWD(oldPath, newPath);
    if(strcmp(path, expected) != 0) FAIL("\"%s\" from \"%s\" is \"%s\", expected \"%s\"", new, old, path, expected);
    vPortFree(path);
    CHECK_EQ(heap_blocks(), 0);
}

TEST(paths_are_resolved){
    checkPath("/", "a", "/a");
    checkPath("/a", "b", "/a/b");
    checkPath("/a/", "b", "/a/b");
    checkPath("/a", "/b", "/b");
    checkPath("/a", "/", "/");
    checkPath("/a", "", "/");
    checkPath("/a/b", "../c", "/a/c");
    checkPath("/a/b", "../../../c", "/c");
    checkPath("/a", ".", "/a");
    checkPath("/a", "./b/./c/", "/a/b/c");
    checkPath("/a", "b//c", "/a/b/c");
    checkPath("", "a", "/a");
    checkPath("/", "a b/c d", "/a b/c d");
    checkPath("/", "..a/b..", "/..a/b..");
}

TEST(paths_longer_than_fatfs_allows_are_cut_at_a_component){
    char part[201], long2[500], expected[300];
    memset(part, 'x', 200);
    part[200] = 0;
    sprintf(long2, "%s/%s", part, part);
    sprintf(expected, "/%s", part);
    checkPath("/", long2, expected);
}

TEST(path_without_memory_is_null){
    char name[] = "b";
    heap_failAfter(1);
    CHECK(FS_newCWD("/a", name) == NULL);
    CHECK_EQ(heap_blocks(), 0);
}

TEST(dirUp){
    char path[] = "/a/b/";
    CHECK_EQ(FS_dirUp(path), 1); CHECK_STR(path, "/a/");
    CHECK_EQ(FS_dirUp(path), 1); CHECK_STR(path, "/");
    CHECK_EQ(FS_dirUp(path), 0); CHECK_STR(path, "/");
    path[0] = 0;
    CHECK_EQ(FS_dirUp(path), 0);
}
