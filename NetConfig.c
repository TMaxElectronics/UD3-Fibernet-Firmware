/*
 * Network settings: the addresses the IP stack is started with (defaults, changed by config.ini), the DHCP switch,
 * the MAC address made from the UD3's serial number, and the "ifconfig" command.
 */
#include <xc.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#include "FreeRTOS.h"
#include "task.h"
#include "FreeRTOS_Sockets.h"
#include "FreeRTOS_IP.h"
#include "FreeRTOS_DHCP.h"
#include "TTerm.h"
#include "NetConfig.h"
#include "AppConfig.h"
#include "SerialLink.h"
#include "ini.h"

static uint8_t MAC_ADDRESS[6] = {DEF_MAC_ADDR};
static uint8_t IP_ADDRESS[4] = {DEF_IP_ADDRESS};
static uint8_t NETMASK[4] = {DEF_NETMASK};
static uint8_t DNSIP[4] = {DEF_DNSIP};
static uint8_t GATEWAYIP[4] = {DEF_GATEWAYIP};

static uint8_t dhcpEnable = pdTRUE;
//set when the IP stack is started: from then on the MAC address can't change any more
static volatile unsigned networkStarted = pdFALSE;

//store an address from the config file in one of the byte arrays FreeRTOS_IPInit() takes
static void storeIP(uint8_t * dst, const char * value){
    uint32_t ip = FreeRTOS_inet_addr(value);
    memcpy(dst, &ip, sizeof(ip));
}

static int NETCFG_iniHandler(void* user, const char* section, const char* name, const char* value){
    #define MATCH(s, n) strcmp(section, s) == 0 && strcmp(name, n) == 0

    if (MATCH("network", "dhcp")) {
        if(strcmp(value,"false")==0){
            NETCFG_setDhcpEnabled(pdFALSE);
        }else{
            NETCFG_setDhcpEnabled(pdTRUE);  
        } 
    } else if (MATCH("network", "ip")) {
        //the addresses are only stored here, FreeRTOS_IPInit() applies them. With DHCP they are the fallback.
        //(they used to be applied only if "dhcp = false" came first, and netmask/gateway/dns were set as the IP)
        storeIP(IP_ADDRESS, value);
    } else if (MATCH("network", "netmask")) {
        storeIP(NETMASK, value);
    } else if (MATCH("network", "gateway")) {
        storeIP(GATEWAYIP, value);
    } else if (MATCH("network", "dns")) {
        storeIP(DNSIP, value);
    } else if (MATCH("com", "baudrate")) {
        int baud = atoi(value);
        if(baud > 0) SERIAL_setBaud(baud);
    } 


    return 1;
}

int NETCFG_loadFile(const char * path){
    return ini_parse(path, NETCFG_iniHandler, NULL);
}

void NETCFG_setMacFromSerial(uint32_t serial){
#ifndef configUSE_DEFAULT_MAC
    //copy the data to the mac adress array. Only possible before the network is started: if the ID
    //arrives late we keep the default MAC address.
    //The check and the write are one step for NETCFG_startStack (another task): otherwise the address could change
    //between the start of the IP stack (which copies it) and ETH_init (which writes it into the LAN9250)
    taskENTER_CRITICAL();
    if(!networkStarted) memcpy(&MAC_ADDRESS[2], &serial, 4);
    taskEXIT_CRITICAL();
#endif
}

const uint8_t * NETCFG_getMac(void){
    return MAC_ADDRESS;
}

void NETCFG_getIpText(char * dst){
    uint32_t ulIPAddress, ulNetMask, ulGatewayAddress, ulDNSServerAddress;
    FreeRTOS_GetAddressConfiguration(&ulIPAddress, &ulNetMask, &ulGatewayAddress, &ulDNSServerAddress);
    FreeRTOS_inet_ntoa(ulIPAddress, dst);
}

void NETCFG_startStack(void){
    //from here on MAC_ADDRESS doesn't change any more (see NETCFG_setMacFromSerial)
    taskENTER_CRITICAL();
    networkStarted = pdTRUE;
    taskEXIT_CRITICAL();
    FreeRTOS_IPInit(IP_ADDRESS, NETMASK, GATEWAYIP, DNSIP, MAC_ADDRESS);
}

void NETCFG_setDhcpEnabled(uint8_t active){
    dhcpEnable = active;
}

uint8_t NETCFG_isDhcpEnabled(){
    return dhcpEnable;
}

eDHCPCallbackAnswer_t xApplicationDHCPHook( eDHCPCallbackPhase_t eDHCPPhase, uint32_t ulIPAddress ){
    
eDHCPCallbackAnswer_t eReturn;

  /* This hook is called in a couple of places during the DHCP process, as
  identified by the eDHCPPhase parameter. */
    switch( eDHCPPhase ){
        case eDHCPPhasePreDiscover  :
        /* A DHCP discovery is about to be sent out.  eDHCPContinue is
        returned to allow the discovery to go out.

        If eDHCPUseDefaults had been returned instead then the DHCP process
        would be stopped and the statically configured IP address would be
        used.

        If eDHCPStopNoChanges had been returned instead then the DHCP
        process would be stopped and whatever the current network
        configuration was would continue to be used. */
        if(dhcpEnable){
            eReturn = eDHCPContinue;
        }else{
            eReturn = eDHCPStopNoChanges;
        }
        break;

    case eDHCPPhasePreRequest  :
      /* An offer has been received from the DHCP server, and the offered
      IP address is passed in the ulIPAddress parameter.  Convert the
      offered and statically allocated IP addresses to 32-bit values. */
      
        /* The sub-domains don?t match, so continue with the DHCP
        process so the offered IP address is used. */
        eReturn = eDHCPContinue;
 
      break;

    default :
      /* Cannot be reached, but set eReturn to prevent compiler warnings
      where compilers are disposed to generating one. */
      eReturn = eDHCPContinue;
      break;
  }

  return eReturn;
}

static void help_ifconfig(TERMINAL_HANDLE * handle){
    ttprintf("\teth0 [ip]\r\n");
    ttprintf("\tnetmask [netmask]\r\n");
    ttprintf("\tgw [gateway]\r\n");
    ttprintf("\tdhcp\r\n");
}

//The address that follows "eth0", "netmask" or "gw": moves on to it, switches DHCP off and sets the address.
//Returns 0 if there is no further argument or it is not an address (DHCP is then already off in the second case)
static unsigned NETCFG_applyAddressArg(uint8_t * currArg, uint8_t argCount, char ** args, void (*setAddress)(uint32_t)){
    if(++(*currArg) >= argCount) return 0;
    dhcpEnable = pdFALSE;
    uint32_t ip = FreeRTOS_inet_addr(args[*currArg]);
    if(!ip) return 0;
    setAddress(ip);
    return 1;
}

uint8_t CMD_ifconfig(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    uint8_t currArg = 0;
    for(;currArg<argCount; currArg++){
        if(strcmp(args[currArg], "-?") == 0){
            help_ifconfig(handle);
            return TERM_CMD_EXIT_SUCCESS;
        }
        if(strcmp(args[currArg], "eth0") == 0){
            if(!NETCFG_applyAddressArg(&currArg, argCount, args, FreeRTOS_SetIPAddress)){
                help_ifconfig(handle);
                return TERM_CMD_EXIT_SUCCESS;
            }
        }
        if(strcmp(args[currArg], "netmask") == 0){
            if(!NETCFG_applyAddressArg(&currArg, argCount, args, FreeRTOS_SetNetmask)){
                help_ifconfig(handle);
                return TERM_CMD_EXIT_SUCCESS;
            }
        }
        if(strcmp(args[currArg], "gw") == 0){
            if(!NETCFG_applyAddressArg(&currArg, argCount, args, FreeRTOS_SetGatewayAddress)){
                help_ifconfig(handle);
                return TERM_CMD_EXIT_SUCCESS;
            }
        }
        if(strcmp(args[currArg], "dhcp") == 0){
            dhcpEnable = pdTRUE;
            vDHCPProcess(pdTRUE);
        }
    }
    
    uint32_t ulIPAddress, ulNetMask, ulGatewayAddress, ulDNSServerAddress;
    char buff[16];
    FreeRTOS_GetAddressConfiguration(&ulIPAddress, &ulNetMask, &ulGatewayAddress, &ulDNSServerAddress);
    ttprintf("eth0\r\x1b[%dCLink type: Ethernet  HWaddr %02x:%02x:%02x:%02x:%02x:%02x\r\n", 7, MAC_ADDRESS[0], MAC_ADDRESS[1], MAC_ADDRESS[2], MAC_ADDRESS[3], MAC_ADDRESS[4], MAC_ADDRESS[5]);
    FreeRTOS_inet_ntoa(ulIPAddress, buff);
    ttprintf("\x1b[%dCinet addr: %s ", 7, buff); 
    FreeRTOS_inet_ntoa(ulNetMask, buff);
    ttprintf("Mask: %s\r\n", buff);
    FreeRTOS_inet_ntoa(ulGatewayAddress, buff);
    ttprintf("\x1b[%dCgateway: %s ", 7, buff);
    FreeRTOS_inet_ntoa(ulDNSServerAddress, buff);
    ttprintf("dns: %s\r\n\n", buff);
    
    return TERM_CMD_EXIT_SUCCESS;
}
