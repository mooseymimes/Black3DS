#ifndef CTR_LAB_LINK_H
#define CTR_LAB_LINK_H

/* One foreground caller. UDS scans, service calls, acknowledgements and
 * keepalives run on a separate worker, including during game loading. */
enum {
    LAB_LINK_OFF, LAB_LINK_HOSTING, LAB_LINK_SEARCHING,
    LAB_LINK_CONNECTED, LAB_LINK_ERROR,
    LAB_LINK_MAX = 1024
};

void lab_link_start(int host);
/* Same queue transport, isolated UDS network and wire protocol. */
void lab_link_start_trade(int host);
int lab_link_poll(void);
int lab_link_state(void);
const char *lab_link_error(void);
void lab_link_close(void);

/* Ordered whole messages, 1..LAB_LINK_MAX bytes. Send copies the data and
 * returns 1 if queued, 0 if busy or disconnected. Idle means every message
 * has reached the other console's queue. Receive returns byte count or 0.
 * Use a buffer large enough for any incoming message. Drain before handling
 * a disconnect so the final result survives the other console exiting. */
int lab_link_send(const void *data, unsigned size);
int lab_link_idle(void);
unsigned lab_link_recv(void *out, unsigned capacity);

#endif
