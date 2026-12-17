/* SPDX-License-Identifier: APSL-2.0 */
/* Native test bindings. This include directory is never on the VM's
 * compilation path. All addresses are local C functions in the test. */
#ifndef RX_TEST_IO
#error "native I/O test only"
#endif
#define RX_HAS_IO 1
#define RX_HAS_THREADS 0
#define RX_HAS_CHANNEL 1
#define RX_HAS_HOSTCALL 1
#define RX_XNU_linux64_hostcall ((uintptr_t)linux64_hostcall)
#define RX_XNU_linux64_chan_open ((uintptr_t)linux64_chan_open)
#define RX_XNU_linux64_chan_close ((uintptr_t)linux64_chan_close)
#define RX_XNU_linux64_chan_read ((uintptr_t)linux64_chan_read)
#define RX_XNU_linux64_chan_write ((uintptr_t)linux64_chan_write)
#define RX_XNU_linux64_chan_state ((uintptr_t)linux64_chan_state)
#define RX_XNU_rx_fki_chan_dispatch ((uintptr_t)rx_fki_chan_dispatch)
#define RX_XNU_rx_fki_io_activate ((uintptr_t)rx_fki_io_activate)
#define RX_XNU_linux64_disk_size ((uintptr_t)linux64_disk_size)
#define RX_XNU_linux64_disk_rw ((uintptr_t)linux64_disk_rw)
#define RX_XNU_linux64_disk_sync ((uintptr_t)linux64_disk_sync)
#define RX_XNU_linux64_input_read ((uintptr_t)linux64_input_read)
#define RX_XNU_linux64_net_send ((uintptr_t)linux64_net_send)
#define RX_XNU_linux64_net_recv ((uintptr_t)linux64_net_recv)
