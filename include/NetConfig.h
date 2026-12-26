/*
 * Network settings (NetConfig.c): addresses, DHCP switch, config.ini, the "ifconfig" command
 */
#ifndef NETCONFIG_INC
#define NETCONFIG_INC

#include <stdint.h>
#include "TTerm.h"

//Reads the config file ([network] dhcp, ip, netmask, gateway, dns and [com] baudrate) and applies what it finds.
//Returns 0 if the whole file was read, the number of the first line that
//couldn't be read (the other lines are applied all the same), or a negative number if there is no file (-1) or no
//memory (-2): nothing was changed then
int NETCFG_loadFile(const char * path);

void NETCFG_setDhcpEnabled(uint8_t active);
uint8_t NETCFG_isDhcpEnabled();

//The MAC address: de:ad plus the four bytes of the UD3's serial number. Ignored once the IP stack is running
void NETCFG_setMacFromSerial(uint32_t serial);
const uint8_t * NETCFG_getMac(void);

//the IP address in use, as text ("192.168.200.100"), into a buffer of NETCFG_IP_TEXT_SIZE bytes
#define NETCFG_IP_TEXT_SIZE 16
void NETCFG_getIpText(char * dst);

//starts the IP stack with the addresses and the MAC address set until now
void NETCFG_startStack(void);

uint8_t CMD_ifconfig(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);

#endif
