;; An SPI port as a .wasm module (an object of kind hw_spi_port, listed as hw_bus_wasm_port): a flash that answers
;; its JEDEC id (EF 40 18) to command 9F, a device that answers each byte inverted to a transfer, and a write of EE
;; refused with -100. Its memory at 0: the microseconds of the delays, the mode and the frequency of the last
;; transaction, its command. Its transaction gets the ops laid out in one buffer: records of 16 bytes (u32 kind,
;; write, read, length), each address an offset from the buffer's start. Its area starts at 1024.
(module
  (memory (export "memory") 1)
  (data (i32.const 16) "\ef\40\18")
  (global $top (mut i32) (i32.const 1024))
  (func (export "cabi_realloc") (param $old i32) (param $old_size i32) (param $align i32) (param $size i32)
        (result i32) (local $at i32)
    (local.set $at (global.get $top))
    (global.set $top (i32.add (global.get $top) (local.get $size)))
    (local.get $at))
  (func (export "transaction") (param $bus i32) (param $mode i32) (param $hz i32) (param $count i32)
        (param $ops i32) (param $size i32) (result i32)
        (local $i i32) (local $record i32) (local $kind i32) (local $write i32) (local $read i32) (local $n i32)
        (local $j i32) (local $byte i32)
    (i32.store (i32.const 4) (local.get $mode))
    (i32.store (i32.const 8) (local.get $hz))
    (block $done
      (loop $op
        (br_if $done (i32.ge_u (local.get $i) (local.get $count)))
        (local.set $record (i32.add (local.get $ops) (i32.shl (local.get $i) (i32.const 4))))
        (local.set $kind (i32.load (local.get $record)))
        (local.set $write (i32.add (local.get $ops) (i32.load offset=4 (local.get $record))))
        (local.set $read (i32.add (local.get $ops) (i32.load offset=8 (local.get $record))))
        (local.set $n (i32.load offset=12 (local.get $record)))
        ;; DELAY_US: counted.
        (if (i32.eq (local.get $kind) (i32.const 4))
          (then (i32.store (i32.const 0) (i32.add (i32.load (i32.const 0)) (local.get $n)))))
        (local.set $j (i32.const 0))
        (block $bytes
          (loop $each
            (br_if $bytes (i32.ge_u (local.get $j) (local.get $n)))
            ;; WRITE: the command; EE refused.
            (if (i32.eq (local.get $kind) (i32.const 1))
              (then
                (local.set $byte (i32.load8_u (i32.add (local.get $write) (local.get $j))))
                (if (i32.eq (local.get $byte) (i32.const 0xee)) (then (return (i32.const -100))))
                (i32.store (i32.const 12) (local.get $byte))))
            ;; READ: the id after 9F, else FF.
            (if (i32.eq (local.get $kind) (i32.const 2))
              (then
                (i32.store8 (i32.add (local.get $read) (local.get $j))
                  (if (result i32) (i32.and (i32.eq (i32.load (i32.const 12)) (i32.const 0x9f))
                                            (i32.lt_u (local.get $j) (i32.const 3)))
                    (then (i32.load8_u (i32.add (i32.const 16) (local.get $j))))
                    (else (i32.const 0xff))))))
            ;; TRANSFER: each byte inverted.
            (if (i32.eq (local.get $kind) (i32.const 3))
              (then
                (i32.store8 (i32.add (local.get $read) (local.get $j))
                  (i32.xor (i32.load8_u (i32.add (local.get $write) (local.get $j))) (i32.const 0xff)))))
            (if (i32.eq (local.get $kind) (i32.const 4)) (then (br $bytes)))
            (local.set $j (i32.add (local.get $j) (i32.const 1)))
            (br $each)))
        (local.set $i (i32.add (local.get $i) (i32.const 1)))
        (br $op)))
    (i32.const 0)))
