package n64_asm_link_names_exporter

foreign import self "system:self"

// Definitions the importing package declares as foreign, and foreign declarations of what it defines.
@(export) shared_word: u32 = 7
Choice :: union { u32, u64 }
@(export) read_choice :: proc "c" () -> u32 { return importer_choice.(u32) or_else 0 }
@(export) shared_proc :: proc "c" () -> u32 { return shared_word + importer_word + importer_proc() }

@(default_calling_convention="c")
foreign self {
	importer_word: u32
	importer_choice: Choice
	importer_proc :: proc() -> u32 ---
}
