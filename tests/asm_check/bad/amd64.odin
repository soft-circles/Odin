#+build amd64
package asm_check_bad

// Checker rejections, one per template and one template per line: the driver matches
// each expected message to the line its template is declared on.

register_typo        :: asm(a: u64) -> (r: u64) { mov r, %rbxx }
