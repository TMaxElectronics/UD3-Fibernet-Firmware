/*
 * FreeRTOS+TCP sockets for the host tests: what a socket receives is scripted, what it sends is recorded.
 */
#ifndef STUB_NET_H
#define STUB_NET_H

#include "FreeRTOS.h"
#include "FreeRTOS_Sockets.h"
#include "FreeRTOS_IP.h"

typedef struct{
    const void * data;      //NULL: nothing arrives, recv returns result after the socket's timeout
    int length;
    int result;
    struct freertos_sockaddr from;
} NetPacket;

struct xSOCKET{
    int inUse, stream, closed, shutdown, connected, bound;
    struct freertos_sockaddr local, remote;
    TickType_t receiveTimeout, sendTimeout;

    //script of the received data. After its end a stream socket is closed by the other side; a datagram socket stops the task
    NetPacket rx[256];
    unsigned rxCount, rxRead, rxOffset;

    //everything sent (stream), NUL terminated
    char tx[65536];
    size_t txLength;
    //every datagram sent
    struct{ size_t offset, length; struct freertos_sockaddr to; } sent[64];
    unsigned sentCount;

    int sendLimit;          //most bytes one send takes, 0: all
    int sendResult;         //if not 0: returned by send once sendFailAfter bytes went through
    size_t sendFailAfter;
};

Socket_t net_newSocket(void);                                       //a connected stream socket for net_accept()
void net_accept(Socket_t socket);                                   //the next FreeRTOS_accept() returns this one
void net_receive(Socket_t socket, const void * data, int length);
void net_receiveText(Socket_t socket, const char * text);
void net_receiveResult(Socket_t socket, int result, int times);     //0: timeout, < 0: error

//sockets created by the firmware, in order (the closed ones as well)
Socket_t net_created(unsigned index);
unsigned net_createdCount(void);
unsigned net_openCount(void);                                       //created by the firmware and not closed

extern void (*net_onCreate)(Socket_t socket);                       //to script a socket the firmware creates
extern void (*net_onSend)(Socket_t socket, const char * data, size_t length);
extern int net_connectResult;
extern unsigned net_sendRefused;                                    //FreeRTOS_sendto() takes nothing and returns 0
extern unsigned net_inIPTask;                                       //what xIsCallingFromIPTask() returns
extern int net_bindFailures;                                        //this many binds fail

//address configuration
extern uint32_t net_ip, net_mask, net_gateway, net_dns;
extern uint8_t net_mac[6];
extern unsigned net_initCount, net_dhcpRestarts;

#endif
