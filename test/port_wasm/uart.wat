;; A uart port as a .wasm module (an object of kind hw_uart_port): its send buffer of 8 bytes at 0 in its memory, the
;; bytes the port took. Its methods take bytes (decision 69), so it exports cabi_realloc; the area it hands out starts
;; at 1024, after the buffer.
(module
  (memory (export "memory") 1)
  (global $used (mut i32) (i32.const 0))
  (global $top (mut i32) (i32.const 1024))
  (func (export "cabi_realloc") (param $old i32) (param $old_size i32) (param $align i32) (param $size i32)
        (result i32) (local $at i32)
    (local.set $at (global.get $top))
    (global.set $top (i32.add (global.get $top) (local.get $size)))
    (local.get $at))
  ;; configure(uart, baud, format): the baud a 1 MHz clock divides to, baud past 1000000 refused.
  (func (export "configure") (param $uart i32) (param $baud i32) (param $format i32) (result i32)
    (if (i32.gt_u (local.get $baud) (i32.const 1000000)) (then (return (i32.const -2))))
    (i32.div_u (i32.const 1000000) (i32.div_u (i32.const 1000000) (local.get $baud))))
  ;; write(uart, data): what fits of data into the send buffer; how many.
  (func (export "write") (param $uart i32) (param $at i32) (param $size i32) (result i32) (local $count i32)
    (local.set $count (i32.sub (i32.const 8) (global.get $used)))
    (if (i32.lt_u (local.get $size) (local.get $count)) (then (local.set $count (local.get $size))))
    (memory.copy (global.get $used) (local.get $at) (local.get $count))
    (global.set $used (i32.add (global.get $used) (local.get $count)))
    (local.get $count))
  ;; close(uart): the buffer emptied.
  (func (export "close") (param $uart i32)
    (global.set $used (i32.const 0))))
