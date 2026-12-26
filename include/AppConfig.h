/*
 * The Fibernet's constants in one place: tasks (name, stack, priority), ports, the serial link to the UD3,
 * timeouts, buffer sizes, file names on the SD card and the network defaults. Constants only, no declarations.
 */
#ifndef APPCONFIG_INC
#define APPCONFIG_INC

#include "FreeRTOS.h"
#include "task.h"

//---------------------------------------------------------------------------------------------------------- tasks
//The names show up in "top". Stack sizes are in words (4 bytes), configMINIMAL_STACK_SIZE is 150.
//FreeRTOS' own tasks are set in FreeRTOSConfig.h (timer service, idle) and FreeRTOSIPConfig.h (IP-task)
#define APP_TASK_SERIAL_SEND_NAME   "SSendTsk"
#define APP_TASK_SERIAL_SEND_STACK  (configMINIMAL_STACK_SIZE + 50)
#define APP_TASK_SERIAL_SEND_PRIO   (tskIDLE_PRIORITY + 4)

#define APP_TASK_SERIAL_RECV_NAME   "SRecvTsk"
#define APP_TASK_SERIAL_RECV_STACK  (configMINIMAL_STACK_SIZE + 175)
#define APP_TASK_SERIAL_RECV_PRIO   (tskIDLE_PRIORITY + 2)

#define APP_TASK_TERM_NAME          "Term"
#define APP_TASK_TERM_STACK         (configMINIMAL_STACK_SIZE + 500)
#define APP_TASK_TERM_PRIO          (tskIDLE_PRIORITY + 2)

#define APP_TASK_STARTUP_NAME       "startTsk"
#define APP_TASK_STARTUP_STACK      (configMINIMAL_STACK_SIZE + 400)
#define APP_TASK_STARTUP_PRIO       (tskIDLE_PRIORITY + 2)

//(started when the start-up task ends; sends the ID requests and probes for the UD3's bootloader)
#define APP_TASK_UD3_MONITOR_NAME   "ud3mon"
#define APP_TASK_UD3_MONITOR_STACK  (configMINIMAL_STACK_SIZE + 25)
#define APP_TASK_UD3_MONITOR_PRIO   (tskIDLE_PRIORITY + 1)

#define APP_TASK_ETH_NAME           "ethTask"
#define APP_TASK_ETH_STACK          (configMINIMAL_STACK_SIZE + 125)
#define APP_TASK_ETH_PRIO           (tskIDLE_PRIORITY + 2)

#define APP_TASK_UDP_DATA_NAME      "udpRecv"
//(deepest call chain found in the disassembly: 592 bytes plus 132 for the context an interrupt saves)
#define APP_TASK_UDP_DATA_STACK     (configMINIMAL_STACK_SIZE + 100)
#define APP_TASK_UDP_DATA_PRIO      (tskIDLE_PRIORITY + 2)

#define APP_TASK_UDP_DISCOVER_NAME  "udpDisc"
//(512 bytes plus 132, with the snprintf of the discovery reply)
#define APP_TASK_UDP_DISCOVER_STACK (configMINIMAL_STACK_SIZE + 100)
#define APP_TASK_UDP_DISCOVER_PRIO  (tskIDLE_PRIORITY + 1)

#define APP_TASK_STATS_NAME         "paCcount"
#define APP_TASK_STATS_STACK        (configMINIMAL_STACK_SIZE)
#define APP_TASK_STATS_PRIO         (tskIDLE_PRIORITY + 1)

#define APP_TASK_FS_NAME            "fs Task"
#define APP_TASK_FS_STACK           (configMINIMAL_STACK_SIZE + 200)
#define APP_TASK_FS_PRIO            (tskIDLE_PRIORITY + 1)

#define APP_TASK_LED_NAME           "LED Task"
#define APP_TASK_LED_STACK          (configMINIMAL_STACK_SIZE)
#define APP_TASK_LED_PRIO           (tskIDLE_PRIORITY + 1)

#define APP_TASK_FTP_NAME           "ftp Task"
#define APP_TASK_FTP_STACK          (configMINIMAL_STACK_SIZE + 50)
#define APP_TASK_FTP_PRIO           (tskIDLE_PRIORITY + 1)

//one per FTP connection
#define APP_TASK_FTP_CLIENT_NAME    "FTP Client"
#define APP_TASK_FTP_CLIENT_STACK   (configMINIMAL_STACK_SIZE + 150)
#define APP_TASK_FTP_CLIENT_PRIO    (tskIDLE_PRIORITY + 1)

//---------------------------------------------------------------------------------------------------------- ports
#define COMMS_DATA_PORT         1337    //UDP: MIN frames from and to the PC
#define COMMS_DISCOVER_PORT     50022   //UDP: discovery ("FINDReq=1;")
#define FTP_SERVER_PORT         21
#define FTP_DATA_PORT           20      //the data connection is opened from this port (active mode only)

//--------------------------------------------------------------------------------------------- serial link to the UD3
//baud rate until config.ini sets another one
#define SERIAL_DEFAULT_BAUD     460800
//TX pin: the PPS output register of RA3. RX pin: the value for U2RXR (PPS input selection, see the data sheet)
#define SERIAL_TX_PIN_REG       (&RPA3R)
#define SERIAL_RX_PIN_CODE      0b0001
//number of buffers that can wait to be sent
#define SERIAL_SENDQUEUE_LENGTH 35

//------------------------------------------------------------------------------------------------------- start-up
//wait before the first try to read the config file, and between the tries (the SD card has to be mounted first)
#define STARTUP_CONFIG_DELAY_MS 200
#define STARTUP_CONFIG_TRIES    5
//how long we wait for the UD3's ID before starting the network without it (default MAC address)
#define ID_TIMEOUT_MS           10000
//how often we ask for the ID while waiting, and afterwards in the background
#define ID_REQUEST_INTERVAL_MS  100
#define ID_RETRY_INTERVAL_MS    500

//------------------------------------------------------------------------------------------ watching the UD3 (UD3.c)
//The monitor task runs every ID_RETRY_INTERVAL_MS. An idle UD3 without a host sends nothing by itself, so after this
//much silence we ask for its ID again in every round (it answers within milliseconds)...
#define UD3_PING_AFTER_MS       2000
//...and after this much silence it counts as lost (15 or more requests without any frame from it)
#define UD3_LOST_TIMEOUT_MS     10000
//a silent UD3 (never answered, or lost) is asked this often whether its bootloader is running, and how long we
//wait for the bootloader's answer (it answers right after the packet)
#define UD3_PROBE_INTERVAL_MS   5000
#define UD3_PROBE_WAIT_MS       100

//--------------------------------------------------------------------------------------------------- buffer sizes
//receive buffer of the data socket: the longest MIN frame on the wire (255 payload bytes, all of them stuffed), the
//same size min.c uses for the frames it forwards (MIN_FORWARD_BUFFER_SIZE in min.h). A longer datagram is cut off
#define COMMS_UDP_BUFFER_SIZE   402
//receive buffer of the discovery socket: the query has 11 bytes, anything longer is not a query
#define FIND_QUERY_BUFFER_SIZE  32
//buffer for the discovery reply
#define FIND_MAX_RESPONSE_SIZE  512
//terminal input waiting to be processed (bytes)
#define COMMS_TERM_STREAM_SIZE  255

//---------------------------------------------------------------------------------------------- files on the SD card
#define CONFIG_FILE_PATH        "config.ini"
//firmware image for the PIC's bootloader, and what it is renamed to once it has been flashed
#define BL_BOOTFILE_PATH        "/boot.hex"
#define BL_BOOTFILE_DONE_PATH   "/bootDone.hex"
//result of the last flash of the UD3
#define BOOT_LOG_PATH           "/UD3_flash.log"
//how often the card detect pin is checked, and the wait after a card was put in
#define FS_CARD_POLL_MS         50

//------------------------------------------------------------------------------------------------ network defaults
//used until config.ini or DHCP say otherwise; the MAC address until the UD3 has sent its ID
#define DEF_MAC_ADDR            0xde,0xad,0xbe,0xef,0xfe,0xed
//if you want to keep the default mac address, uncomment the following line (networking will still wait for the UD3 info)
//#define configUSE_DEFAULT_MAC
#define DEF_IP_ADDRESS          192,168,200,100
#define DEF_NETMASK             255,255,255,0
#define DEF_DNSIP               0,0,0,0
#define DEF_GATEWAYIP           0,0,0,0

#endif
