/* NetLoader only. The selected launch host is the only reconnect target.
 * Leave startup compatible with stock 3dslink. All in-game I/O is bounded
 * and nonblocking, including a retry when the access point comes back. */
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
static int link_fd=-1;
static u32 *socket_mem;
static struct {
    int pending, established;
    u64 next, started, last_ack, checked;
    unsigned queued;
    char tail[8192];
} uplink;

static void link_lost(u64 now)
{
    if (link_fd>=0) close(link_fd);
    link_fd=-1;
    uplink.pending=0;
    uplink.last_ack=0;
    uplink.next=now+3ull*SYSCLOCK_ARM11;
    /* No partial line may straddle TCP connections. The next periodic
     * report is self contained. Do not spill reports to the SD card. */
    uplink.queued=0;
}

static void link_drain(void)
{
    if (!uplink.queued) return;
    ssize_t n=send(link_fd,uplink.tail,uplink.queued,MSG_DONTWAIT|MSG_NOSIGNAL);
    if (n>0) {
        uplink.queued-=(unsigned)n;
        if (uplink.queued) memmove(uplink.tail,uplink.tail+n,uplink.queued);
    } else if (!n || (errno!=EAGAIN && errno!=EWOULDBLOCK && errno!=EINTR))
        link_lost(svcGetSystemTick());
}

static void stream_line(const char *line)
{
    if (link_fd<0 || uplink.pending) return;
    size_t len=strlen(line);
    if (len>sizeof uplink.tail-uplink.queued) {
        link_lost(svcGetSystemTick());
        return;
    }
    memcpy(uplink.tail+uplink.queued,line,len);
    uplink.queued+=(unsigned)len;
    link_drain();
}

static void link_hello(void)
{
    uplink.pending=0;
    stream_line(uplink.established ? "CTR link resumed\n" : "CTR link ready\n");
    uplink.established=1;
}

void ctr_link_tick(void)
{
    if (!socket_mem) return;
    const u64 now=svcGetSystemTick();
    if (link_fd<0) {
        if (now<uplink.next) return;
        link_fd=socket(AF_INET,SOCK_STREAM,0);
        if (link_fd<0 || fcntl(link_fd,F_SETFL,O_NONBLOCK)<0) {
            link_lost(now);
            return;
        }
        struct sockaddr_in to={.sin_family=AF_INET,.sin_port=htons(LINK3DS_COMM_PORT),
                               .sin_addr=__3dslink_host};
        if (!connect(link_fd,(struct sockaddr *)&to,sizeof to)) {
            link_hello();
        } else if (errno==EINPROGRESS || errno==EWOULDBLOCK || errno==EALREADY) {
            uplink.started=now;
            uplink.pending=1;
        } else link_lost(now);
        return;
    }
    if (uplink.pending) {
        struct pollfd fd={.fd=link_fd,.events=POLLOUT};
        int rc=poll(&fd,1,0);
        if (rc>0 && (fd.revents&POLLOUT) && !(fd.revents&(POLLERR|POLLHUP|POLLNVAL))) {
            int err=0;
            socklen_t size=sizeof err;
            if (!getsockopt(link_fd,SOL_SOCKET,SO_ERROR,&err,&size) && !err) {
                link_hello();
                return;
            }
        }
        if (rc || now-uplink.started>8ull*SYSCLOCK_ARM11) link_lost(now);
        return;
    }
    link_drain();
    if (link_fd<0 || now-uplink.checked<SYSCLOCK_ARM11) return;
    uplink.checked=now;
    char ack[32];
    ssize_t n=recv(link_fd,ack,sizeof ack,MSG_DONTWAIT);
    if (n>0 && memchr(ack,'+',n)) uplink.last_ack=now;
    /* Original receivers do not acknowledge and remain fully supported. */
    if (!n || (n<0 && errno!=EAGAIN && errno!=EWOULDBLOCK && errno!=EINTR) ||
        (uplink.last_ack && now-uplink.last_ack>24ull*SYSCLOCK_ARM11)) link_lost(now);
}
