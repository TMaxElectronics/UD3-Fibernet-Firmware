#include <stdio.h>
#include <string.h>
#include "test.h"
#include "stub_rtos.h"
#include "stub_net.h"
#include "FreeRTOS_DHCP.h"

static struct xSOCKET sockets[16];
static unsigned socketCount = 0;
static Socket_t created[16];
static unsigned createdCount = 0;
static Socket_t accepted[8];
static unsigned acceptCount = 0, acceptRead = 0;

void (*net_onCreate)(Socket_t socket) = NULL;
void (*net_onSend)(Socket_t socket, const char * data, size_t length) = NULL;
int net_connectResult = 0;
unsigned net_sendRefused = 0;
unsigned net_inIPTask = 0;
BaseType_t xIsCallingFromIPTask(void){ return net_inIPTask ? pdTRUE : pdFALSE; }
int net_bindFailures = 0;

uint32_t net_ip, net_mask, net_gateway, net_dns;
uint8_t net_mac[6];
unsigned net_initCount, net_dhcpRestarts;

static Socket_t newSocket(int stream){
    if(socketCount == 16) FAIL("too many sockets");
    Socket_t socket = &sockets[socketCount++];
    socket->inUse = 1;
    socket->stream = stream;
    socket->receiveTimeout = ipconfigSOCK_DEFAULT_RECEIVE_BLOCK_TIME;
    return socket;
}

static void check(ConstSocket_t socket, const char * call){
    if(socket == NULL || socket == FREERTOS_INVALID_SOCKET) FAIL("%s on an invalid socket", call);
    if(socket->closed) FAIL("%s on a closed socket", call);
}

Socket_t net_newSocket(void){ Socket_t s = newSocket(1); s->connected = 1; return s; }
void net_accept(Socket_t socket){ accepted[acceptCount++] = socket; }

void net_receive(Socket_t socket, const void * data, int length){
    if(socket->rxCount == 256) FAIL("too much scripted data");
    socket->rx[socket->rxCount++] = (NetPacket){.data = data, .length = length};
}
void net_receiveText(Socket_t socket, const char * text){ net_receive(socket, text, strlen(text)); }
void net_receiveResult(Socket_t socket, int result, int times){
    while(times--){
        net_receive(socket, NULL, 0);
        socket->rx[socket->rxCount - 1].result = result;
    }
}

Socket_t net_created(unsigned index){
    if(index >= createdCount) FAIL("the firmware only created %u sockets", createdCount);
    return created[index];
}
unsigned net_createdCount(void){ return createdCount; }
unsigned net_openCount(void){
    unsigned count = 0;
    for(unsigned i = 0; i < createdCount; i++) count += !created[i]->closed;
    return count;
}

Socket_t FreeRTOS_socket(BaseType_t domain, BaseType_t type, BaseType_t protocol){
    Socket_t socket = newSocket(type == FREERTOS_SOCK_STREAM);
    created[createdCount++] = socket;
    if(net_onCreate != NULL) net_onCreate(socket);
    return socket;
}

BaseType_t FreeRTOS_setsockopt(Socket_t socket, int32_t level, int32_t option, const void * value, size_t length){
    check(socket, "setsockopt");
    if(option == FREERTOS_SO_RCVTIMEO) socket->receiveTimeout = *(const TickType_t *) value;
    if(option == FREERTOS_SO_SNDTIMEO) socket->sendTimeout = *(const TickType_t *) value;
    return 0;
}

BaseType_t FreeRTOS_bind(Socket_t socket, struct freertos_sockaddr const * address, socklen_t length){
    check(socket, "bind");
    if(net_bindFailures > 0){ net_bindFailures--; return -pdFREERTOS_ERRNO_EADDRINUSE; }
    socket->local = *address;
    socket->bound = 1;
    return 0;
}

BaseType_t FreeRTOS_listen(Socket_t socket, BaseType_t backlog){ check(socket, "listen"); return 0; }

Socket_t FreeRTOS_accept(Socket_t server, struct freertos_sockaddr * address, socklen_t * length){
    check(server, "accept");
    if(acceptRead == acceptCount) task_stop();
    return accepted[acceptRead++];
}

BaseType_t FreeRTOS_connect(Socket_t socket, struct freertos_sockaddr * address, socklen_t length){
    check(socket, "connect");
    if(net_connectResult != 0){ rtos_ticks += socket->receiveTimeout; return net_connectResult; }
    socket->remote = *address;
    socket->connected = 1;
    return 0;
}

static int32_t receive(Socket_t socket, void * buffer, size_t size, struct freertos_sockaddr * from){
    if(socket->rxRead == socket->rxCount){
        if(!socket->stream) task_stop();
        return -pdFREERTOS_ERRNO_ENOTCONN;
    }
    NetPacket * packet = &socket->rx[socket->rxRead];
    if(from != NULL) *from = packet->from;
    if(packet->data == NULL){
        socket->rxRead++;
        if(packet->result == 0) rtos_ticks += socket->receiveTimeout;
        return packet->result;
    }
    size_t length = packet->length - socket->rxOffset;
    if(length > size) length = size;
    memcpy(buffer, (const uint8_t *) packet->data + socket->rxOffset, length);
    socket->rxOffset += length;
    //the rest of a datagram that doesn't fit is lost
    if(!socket->stream || socket->rxOffset == packet->length){
        socket->rxRead++;
        socket->rxOffset = 0;
    }
    return length;
}

BaseType_t FreeRTOS_recv(Socket_t socket, void * buffer, size_t size, BaseType_t flags){
    check(socket, "recv");
    if(!socket->connected || socket->shutdown) return -pdFREERTOS_ERRNO_ENOTCONN;
    return receive(socket, buffer, size, NULL);
}

int32_t FreeRTOS_recvfrom(Socket_t socket, void * buffer, size_t size, BaseType_t flags, struct freertos_sockaddr * from, socklen_t * fromLength){
    check(socket, "recvfrom");
    return receive(socket, buffer, size, from);
}

static void record(Socket_t socket, const void * data, size_t length){
    if(socket->txLength + length >= sizeof(socket->tx)) FAIL("too much data sent");
    memcpy(&socket->tx[socket->txLength], data, length);
    socket->txLength += length;
    socket->tx[socket->txLength] = 0;
    if(net_onSend != NULL) net_onSend(socket, data, length);
}

BaseType_t FreeRTOS_send(Socket_t socket, const void * data, size_t length, BaseType_t flags){
    check(socket, "send");
    if(!socket->connected || socket->shutdown) return -pdFREERTOS_ERRNO_ENOTCONN;
    if(socket->sendResult != 0 && socket->txLength >= socket->sendFailAfter){
        if(socket->sendResult == -pdFREERTOS_ERRNO_ENOSPC) rtos_ticks += socket->sendTimeout;
        return socket->sendResult;
    }
    if(socket->sendLimit > 0 && length > socket->sendLimit) length = socket->sendLimit;
    record(socket, data, length);
    return length;
}

int32_t FreeRTOS_sendto(Socket_t socket, const void * data, size_t length, BaseType_t flags, const struct freertos_sockaddr * to, socklen_t toLength){
    check(socket, "sendto");
    if(net_sendRefused) return 0;
    if(socket->sentCount == 64) FAIL("too many datagrams sent");
    socket->sent[socket->sentCount].offset = socket->txLength;
    socket->sent[socket->sentCount].length = length;
    socket->sent[socket->sentCount++].to = *to;
    record(socket, data, length);
    return length;
}

BaseType_t FreeRTOS_shutdown(Socket_t socket, BaseType_t how){ check(socket, "shutdown"); socket->shutdown = 1; return 0; }

BaseType_t FreeRTOS_closesocket(Socket_t socket){ check(socket, "closesocket"); socket->closed = 1; return 0; }

//------------------------------------------------------------------------------------------------------------ addresses
//0 for anything that isn't four numbers up to 255, like the real one
uint32_t FreeRTOS_inet_addr(const char * text){
    unsigned a, b, c, d;
    char rest;
    if(sscanf(text, "%u.%u.%u.%u%c", &a, &b, &c, &d, &rest) != 4) return 0;
    if(a > 255 || b > 255 || c > 255 || d > 255) return 0;
    return FreeRTOS_inet_addr_quick(a, b, c, d);
}

const char * FreeRTOS_inet_ntoa(uint32_t address, char * buffer){
    sprintf(buffer, "%u.%u.%u.%u", address & 0xff, (address >> 8) & 0xff, (address >> 16) & 0xff, address >> 24);
    return buffer;
}

const uint8_t * FreeRTOS_GetMACAddress(void){ return net_mac; }

void FreeRTOS_GetAddressConfiguration(uint32_t * ip, uint32_t * mask, uint32_t * gateway, uint32_t * dns){
    *ip = net_ip; *mask = net_mask; *gateway = net_gateway; *dns = net_dns;
}

void FreeRTOS_SetIPAddress(uint32_t ip){ net_ip = ip; }
void FreeRTOS_SetNetmask(uint32_t mask){ net_mask = mask; }
void FreeRTOS_SetGatewayAddress(uint32_t gateway){ net_gateway = gateway; }
void vDHCPProcess(BaseType_t reset){ net_dhcpRestarts++; }

BaseType_t FreeRTOS_IPInit(const uint8_t ip[4], const uint8_t mask[4], const uint8_t gateway[4], const uint8_t dns[4], const uint8_t mac[6]){
    memcpy(&net_ip, ip, 4); memcpy(&net_mask, mask, 4); memcpy(&net_gateway, gateway, 4); memcpy(&net_dns, dns, 4);
    memcpy(net_mac, mac, 6);
    net_initCount++;
    return pdPASS;
}
