;; A pulse port as a .wasm module (an object of kind hw_pulse_port): what it is sent, logged from 0 in its memory
;; (the log's length at 252), and captures it makes up: item i is idle_ns + i, three at most. Its methods take bytes
;; (decision 69), so it exports cabi_realloc; the area it hands out starts at 1024.
(module
  (memory (export "memory") 1)
  (global $top (mut i32) (i32.const 1024))
  (func (export "cabi_realloc") (param $old i32) (param $old_size i32) (param $align i32) (param $size i32)
        (result i32) (local $at i32)
    (local.set $at (global.get $top))
    (global.set $top (i32.add (global.get $top) (local.get $size)))
    (local.get $at))
  ;; Bytes at $at onto the log.
  (func $log (param $at i32) (param $size i32)
    (memory.copy (i32.load (i32.const 252)) (local.get $at) (local.get $size))
    (i32.store (i32.const 252) (i32.add (i32.load (i32.const 252)) (local.get $size))))
  ;; A number onto the log.
  (func $log_number (param $value i32)
    (i32.store (i32.load (i32.const 252)) (local.get $value))
    (i32.store (i32.const 252) (i32.add (i32.load (i32.const 252)) (i32.const 4))))
  ;; configure(pin, flags): a pin past 255 refused (-WM_EINVAL).
  (func (export "configure") (param $pin i32) (param $flags i32) (result i32)
    (if (i32.gt_u (local.get $pin) (i32.const 255)) (then (return (i32.const -2))))
    (i32.const 0))
  ;; send(pin, items, carrier_hz): the items, then the carrier.
  (func (export "send") (param $pin i32) (param $at i32) (param $size i32) (param $carrier i32) (result i32)
    (call $log (local.get $at) (local.get $size))
    (call $log_number (local.get $carrier))
    (i32.const 0))
  ;; send_bits(pin, data, timing x 4): the data, then the four times.
  (func (export "send_bits") (param $pin i32) (param $at i32) (param $size i32) (param $t0 i32) (param $t1 i32)
        (param $t2 i32) (param $t3 i32) (result i32)
    (call $log (local.get $at) (local.get $size))
    (call $log_number (local.get $t0))
    (call $log_number (local.get $t1))
    (call $log_number (local.get $t2))
    (call $log_number (local.get $t3))
    (i32.const 0))
  ;; receive(pin, items, idle_ns, timeout_ms): idle_ns + i into item i, as many as fit, three at most.
  (func (export "receive") (param $pin i32) (param $at i32) (param $size i32) (param $idle i32) (param $timeout i32)
        (result i32) (local $count i32) (local $i i32)
    (local.set $count (i32.shr_u (local.get $size) (i32.const 2)))
    (if (i32.gt_u (local.get $count) (i32.const 3)) (then (local.set $count (i32.const 3))))
    (block $done
      (loop $items
        (br_if $done (i32.ge_u (local.get $i) (local.get $count)))
        (i32.store (i32.add (local.get $at) (i32.shl (local.get $i) (i32.const 2)))
                   (i32.add (local.get $idle) (local.get $i)))
        (local.set $i (i32.add (local.get $i) (i32.const 1)))
        (br $items)))
    (local.get $count))
  (func (export "finish") (param $pin i32))
  (func (export "release") (param $pin i32))
  (func (export "resolution") (result i32) (i32.const 25)))
