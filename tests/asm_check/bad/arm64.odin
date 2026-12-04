#+build arm64
package asm_check_bad

// Checker rejections, one per template and one template per line: the driver matches
// each expected message to the line its template is declared on.

failed_operand      :: asm(a: u64) -> (r: u64) { add r, a, %bogus }
output_pin_sp       :: asm(a: u64) -> (r: u64) [r = %sp] { mov %sp, a }
