#if !defined(GB_SYSTEM_WINDOWS)
#include <spawn.h>
extern char **environ;
#endif
#if defined(GB_SYSTEM_OSX)
#include <mach-o/dyld.h>
#endif

// This module's boundary is the two request/result operations below:
// n64_prepare_build validates a complete set of parsed build settings, and
// n64_package_rom packages already-compiled and flattened link inputs. Keep
// compiler globals and linker entities in the adapter in linker.cpp.
// N64BuildSettings itself lives in n64_build.hpp so BuildContext can hold it.
struct N64PrepareBuildRequest {
	bool is_n64_target;
	bool n64_options_given;
	bool rom_options_given;
	bool command_does_build;
	bool is_build_command;
	BuildModeKind build_mode;
	LTOKind lto_kind;
	RelocMode reloc_mode;
	bool no_crt;
	bool no_entry_point;
	LinkerChoice linker_choice;
	bool print_linker_flags;
	N64BuildSettings settings;
};

struct N64ForeignLibrary {
	String name;
	String extra_linker_flags;
	Slice<String> paths;
};

enum N64Step {
	N64Step_n64sym,
	N64Step_n64elfcompress,
	N64Step_mkdfs,
	N64Step_n64tool,
	N64Step_ed64romconfig,
	N64Step_n64metadata,
	N64Step_cc,
	N64Step_cxx,
	N64Step_n64dso,
	N64Step_n64dso_extern,
	N64Step_n64dso_msym,
	N64Step_COUNT,
};

gb_global char const *n64_step_names[N64Step_COUNT] = {
	"n64sym", "n64elfcompress", "mkdfs", "n64tool", "ed64romconfig", "n64metadata", "cc", "c++",
	"n64dso", "n64dso-extern", "n64dso-msym",
};

// Whether -n64-pack runs the step in place of the SDK description's tool.
gb_internal bool n64_step_runs_pack(N64BuildSettings const &settings, N64Step step) {
	bool packable = step == N64Step_n64elfcompress || step == N64Step_mkdfs || step == N64Step_n64tool ||
	                step == N64Step_ed64romconfig;
	return packable && settings.pack.len > 0;
}

// raw is the word as the description spells it, for diagnostics; value has its placeholders expanded.
struct N64SdkWord {
	String raw;
	String value;
};

struct N64SdkDescription {
	String path;
	String gcc_runtime;
	bool   names_gcc;
	Array<N64SdkWord> require;
	Array<String> startup;
	Array<String> library_dirs;
	Array<String> libraries;
	String linker_script;
	String dso_linker_script;
	Array<String> link_flags;
	Array<String> system_libraries;
	Array<String> finish;
	Array<String> sdk_libraries;
	N64SdkWord tools[N64Step_COUNT];
	String rom_files_dir;
	String rom_files_suffix;
};

struct N64BuildRequest {
	N64BuildSettings settings;
	N64SdkDescription sdk;
	bool show_system_calls;
	bool keep_temp_files;
	String output_filename;
	String output_name;
	String extra_linker_flags;
	Array<String> object_paths;
	Array<N64ForeignLibrary> foreign_libraries;
};

struct N64BuildResult {
	i32 exit_code;
	String intermediates_path;
};

gb_internal String n64_path_join(gbAllocator allocator, String const &directory, String const &name) {
	if (directory.len > 0 && (directory[directory.len-1] == '/' || directory[directory.len-1] == '\\')) {
		return concatenate_strings(allocator, directory, name);
	}
	return concatenate3_strings(allocator, directory, STR_LIT("/"), name);
}

gb_internal bool n64_sdk_tool_is_executable(String const &path) {
	char const *path_c = alloc_cstring(temporary_allocator(), path);
	if (!gb_file_exists(path_c) || path_is_directory(path)) {
		return false;
	}
#if defined(GB_SYSTEM_WINDOWS)
	return true;
#else
	return access(path_c, X_OK) == 0;
#endif
}

#if !defined(ODIN_LLVM_BINDIR)
#define ODIN_LLVM_BINDIR ""
#endif

// RSP microcode builds with the clang, ld.lld and llvm-objcopy of the LLVM fork. ODIN_N64_LLVM_BIN names their
// directory; without it they are in the bindir of the LLVM the compiler was built against.
gb_internal String n64_llvm_bindir() {
	char const *environment = gb_get_env("ODIN_N64_LLVM_BIN", permanent_allocator());
	if (environment != nullptr && environment[0] != '\0') {
		return make_string_c(environment);
	}
	return STR_LIT(ODIN_LLVM_BINDIR);
}

gb_internal String n64_llvm_tool(char const *name) {
	return n64_path_join(permanent_allocator(), n64_llvm_bindir(), make_string_c(name));
}

// The names n64sym runs under $N64_INST/bin, and the LLVM tools linked there under them.
gb_global char const *n64_sym_tools[][2] = {{"mips64-elf-objdump", "llvm-objdump"}, {"mips64-elf-addr2line", "llvm-addr2line"}};

gb_internal String n64_sanitized_rom_title(String const &source) {
	gbString title = gb_string_make_reserve(permanent_allocator(), 21);
	for (isize index = 0; index < source.len && gb_string_length(title) < 20; index += 1) {
		char c = cast(char)source[index];
		if (gb_char_is_alphanumeric(c) || c == ' ' || c == '-' || c == '_') {
			title = gb_string_append_length(title, &c, 1);
		} else {
			title = gb_string_appendc(title, "_");
		}
	}
	if (gb_string_length(title) == 0) {
		title = gb_string_appendc(title, "Odin N64");
	}
	return make_string_c(title);
}

// The GCC package's lib/gcc/mips64-elf/<version> directory, which holds the crt objects and libgcc.a, or an empty
// string when the SDK has none.
gb_internal String n64_gcc_runtime_dir(String const &sdk_root) {
	String parent = n64_path_join(permanent_allocator(), sdk_root, STR_LIT("lib/gcc/mips64-elf"));
	Array<FileInfo> entries = {};
	if (read_directory(parent, &entries) != ReadDirectory_None) {
		return {};
	}
	char const *files[] = {"crti.o", "crtbegin.o", "crtend.o", "crtn.o", "libgcc.a"};
	String found = {};
	for (FileInfo const &entry : entries) {
		bool complete = path_is_directory(entry.fullpath);
		for (char const *file : files) {
			String path = n64_path_join(temporary_allocator(), entry.fullpath, make_string_c(file));
			complete = complete && gb_file_exists(alloc_cstring(temporary_allocator(), path));
		}
		if (complete) {
			if (found.len != 0) {
				return {};
			}
			found = entry.fullpath;
		}
	}
	return found;
}

// ---- SDK description --------------------------------------------------------
// An SDK description declares what an N64 SDK supplies to a ROM build: the files it requires, the startup objects and
// linker script of its link, and the tool each packaging step runs. -n64-sdk names one; without it the SDK root's
// odin-n64.sdk is used, else n64_libdragon_sdk_description, which declares libdragon as n64.mk builds a ROM.
// Each line is a key followed by whitespace-separated words, in which {sdk} is the SDK root, {dir} the description's
// directory and {gcc} the SDK's single lib/gcc/mips64-elf/<version> directory. A '#' starts a comment line.

// libdragon's SDK description: the link mips64-elf-g++ drives with n64.mk's N64_LDFLAGS, and n64.mk's ROM recipe. When
// a libdragon bump changes either, mirror it here and in N64_BUILD.md.
gb_global char const n64_libdragon_sdk_description[] =
	"require {sdk}/mips64-elf/lib/libdragon.a {sdk}/mips64-elf/lib/libdragonsys.a {sdk}/mips64-elf/lib/n64.ld\n"
	"require {sdk}/mips64-elf/lib/libc.a {sdk}/mips64-elf/lib/libm.a {sdk}/mips64-elf/lib/libstdc++.a\n"
	"startup {gcc}/crti.o {gcc}/crtbegin.o\n"
	"library-dir {gcc} {sdk}/mips64-elf/lib\n"
	"libraries -ldragon -lm -ldragonsys\n"
	"linker-script n64.ld\n"
	"link-flags --gc-sections --wrap __do_global_ctors -z max-page-size=4096\n"
	"system-libraries -lstdc++ -lm -lc -lgcc\n"
	"finish {gcc}/crtend.o {gcc}/crtn.o\n"
	"sdk-library c m dragon dragonsys\n"
	"tool n64sym {sdk}/bin/n64sym\n"
	"tool n64elfcompress {sdk}/bin/n64elfcompress\n"
	"tool mkdfs {sdk}/bin/mkdfs\n"
	"tool n64tool {sdk}/bin/n64tool\n"
	"tool ed64romconfig {sdk}/bin/ed64romconfig\n"
	"tool n64metadata {sdk}/bin/n64metadata\n"
	"rom-files {sdk}/mips64-elf/include .version\n";

// The SDK root's odin-n64.sdk, or an empty path for the built-in libdragon description.
gb_internal String n64_default_sdk_description(String const &sdk_root) {
	String declared = n64_path_join(permanent_allocator(), sdk_root, STR_LIT("odin-n64.sdk"));
	char const *declared_c = alloc_cstring(temporary_allocator(), declared);
	if (gb_file_exists(declared_c) && !path_is_directory(declared)) {
		return declared;
	}
	return {};
}

// A required file or tool as diagnostics name it: relative to the SDK root when the description spells it so.
gb_internal String n64_sdk_display(N64SdkWord const &word) {
	if (string_starts_with(word.raw, STR_LIT("{sdk}/"))) {
		return substring(word.raw, 6, word.raw.len);
	}
	return word.value;
}

gb_internal void n64_split_words(Array<String> *words, String const &text) {
	isize start = -1;
	for (isize index = 0; index <= text.len; index += 1) {
		bool space = index == text.len || gb_char_is_space(cast(char)text[index]);
		if (!space && start < 0) {
			start = index;
		} else if (space && start >= 0) {
			array_add(words, substring(text, start, index));
			start = -1;
		}
	}
}

gb_internal bool n64_expand_sdk_word(N64SdkDescription *description, String const &sdk_root, String const &raw, String *value) {
	gbString expanded = gb_string_make(permanent_allocator(), "");
	for (isize index = 0; index < raw.len; index += 1) {
		if (raw[index] != '{') {
			expanded = gb_string_append_length(expanded, &raw.text[index], 1);
			continue;
		}
		isize close = string_index_byte(substring(raw, index, raw.len), '}');
		if (close < 0) {
			return false;
		}
		String name = substring(raw, index+1, index+close);
		String replacement = {};
		if (name == "sdk") {
			replacement = sdk_root;
		} else if (name == "dir") {
			replacement = directory_from_path(description->path);
		} else if (name == "gcc") {
			if (!description->names_gcc) {
				description->names_gcc = true;
				description->gcc_runtime = n64_gcc_runtime_dir(sdk_root);
			}
			replacement = description->gcc_runtime;
		} else {
			return false;
		}
		expanded = gb_string_append_length(expanded, replacement.text, replacement.len);
		index += close;
	}
	*value = make_string(cast(u8 *)expanded, gb_string_length(expanded));
	return true;
}

gb_internal bool n64_load_sdk_description(N64BuildSettings const &settings, N64SdkDescription *description) {
	gbAllocator a = permanent_allocator();
	*description = {};
	description->path = settings.sdk_description;
	array_init(&description->require, a);
	Array<String> *word_lists[] = {
		&description->startup, &description->library_dirs, &description->libraries, &description->link_flags,
		&description->system_libraries, &description->finish, &description->sdk_libraries,
	};
	char const *word_keys[] = {"startup", "library-dir", "libraries", "link-flags", "system-libraries", "finish", "sdk-library"};
	for (Array<String> *list : word_lists) {
		array_init(list, a);
	}

	String text = make_string_c(n64_libdragon_sdk_description);
	if (description->path.len == 0) {
		description->path = STR_LIT("libdragon (built in)");
	} else {
		gbFileContents contents = gb_file_read_contents(a, false, alloc_cstring(temporary_allocator(), description->path));
		if (contents.data == nullptr) {
			gb_printf_err("N64 SDK description %.*s cannot be read\n", LIT(description->path));
			return false;
		}
		text = make_string(cast(u8 *)contents.data, contents.size);
	}
	String path = description->path;
	isize line_number = 0;
	while (text.len > 0) {
		line_number += 1;
		isize newline = string_index_byte(text, '\n');
		String line = newline < 0 ? text : substring(text, 0, newline);
		text = newline < 0 ? String{} : substring(text, newline+1, text.len);
		line = string_trim_whitespace(line);
		if (line.len == 0 || line[0] == '#') {
			continue;
		}
		Array<String> words = {};
		array_init(&words, temporary_allocator());
		n64_split_words(&words, line);
		String key = words[0];
		Array<N64SdkWord> values = {};
		array_init(&values, a);
		isize first_expanded = key == "tool" ? 2 : 1;
		for (isize index = 1; index < words.count; index += 1) {
			N64SdkWord word = {words[index], words[index]};
			if (index >= first_expanded && !n64_expand_sdk_word(description, settings.sdk_root, words[index], &word.value)) {
				gb_printf_err("N64 SDK description %.*s:%td: unknown placeholder in '%.*s'\n", LIT(path), line_number, LIT(words[index]));
				return false;
			}
			array_add(&values, word);
		}
		// Paths the build opens or runs are absolute, so a description cannot reach a file through the working
		// directory; a linker script without a directory is found through library-dir. A {gcc} word is left to the
		// GCC runtime diagnostic when the SDK has no single runtime.
		bool paths = key == "require" || key == "startup" || key == "finish" || key == "library-dir" || key == "tool" ||
		             key == "rom-files" || key == "linker-script" || key == "dso-linker-script";
		for (isize index = 0; paths && index < values.count; index += 1) {
			N64SdkWord const &word = values[index];
			bool path_word = key == "tool" ? index == 1 : key == "rom-files" ? index == 0 :
			                 key == "linker-script" ? string_index_byte(word.raw, '/') >= 0 : true;
			bool unresolved_gcc = description->names_gcc && description->gcc_runtime.len == 0 &&
			                      string_contains_string(word.raw, STR_LIT("{gcc}"));
			if (path_word && !unresolved_gcc && (word.value.len == 0 || word.value[0] != '/')) {
				gb_printf_err("N64 SDK description %.*s:%td: '%.*s' must be an absolute path; start it with /, {sdk}, {dir} or {gcc}\n",
				              LIT(path), line_number, LIT(word.raw));
				return false;
			}
		}

		bool known = false;
		for (isize list = 0; list < gb_count_of(word_keys); list += 1) {
			if (key == make_string_c(word_keys[list])) {
				known = true;
				for (N64SdkWord const &word : values) {
					array_add(word_lists[list], word.value);
				}
			}
		}
		if (key == "require") {
			known = true;
			for (N64SdkWord const &word : values) {
				array_add(&description->require, word);
			}
		} else if (key == "linker-script") {
			known = true;
			if (values.count != 1 || description->linker_script.len > 0) {
				gb_printf_err("N64 SDK description %.*s:%td: 'linker-script' takes one path and appears once\n", LIT(path), line_number);
				return false;
			}
			description->linker_script = values[0].value;
		} else if (key == "dso-linker-script") {
			known = true;
			if (values.count != 1 || description->dso_linker_script.len > 0) {
				gb_printf_err("N64 SDK description %.*s:%td: 'dso-linker-script' takes one path and appears once\n", LIT(path), line_number);
				return false;
			}
			description->dso_linker_script = values[0].value;
		} else if (key == "rom-files") {
			known = true;
			if (values.count != 2 || description->rom_files_dir.len > 0) {
				gb_printf_err("N64 SDK description %.*s:%td: 'rom-files' takes a directory and a file name suffix and appears once\n",
				              LIT(path), line_number);
				return false;
			}
			description->rom_files_dir = values[0].value;
			description->rom_files_suffix = values[1].value;
		} else if (key == "tool") {
			known = true;
			if (values.count != 2) {
				gb_printf_err("N64 SDK description %.*s:%td: 'tool' takes a packaging step and one path\n", LIT(path), line_number);
				return false;
			}
			isize step = -1;
			for (isize index = 0; index < N64Step_COUNT; index += 1) {
				if (values[0].raw == make_string_c(n64_step_names[index])) {
					step = index;
				}
			}
			if (step < 0) {
				gb_printf_err("N64 SDK description %.*s:%td: unknown packaging step '%.*s'\n", LIT(path), line_number, LIT(values[0].raw));
				return false;
			}
			if (description->tools[step].value.len > 0) {
				gb_printf_err("N64 SDK description %.*s:%td: 'tool %s' appears twice\n", LIT(path), line_number, n64_step_names[step]);
				return false;
			}
			description->tools[step] = values[1];
		}
		if (!known) {
			gb_printf_err("N64 SDK description %.*s:%td: unknown key '%.*s'\n", LIT(path), line_number, LIT(key));
			return false;
		}
		if (values.count == 0) {
			gb_printf_err("N64 SDK description %.*s:%td: '%.*s' takes at least one word\n", LIT(path), line_number, LIT(key));
			return false;
		}
	}
	if (description->linker_script.len == 0) {
		gb_printf_err("N64 SDK description %.*s: declares no linker-script\n", LIT(path));
		return false;
	}
	if (description->tools[N64Step_n64tool].value.len == 0) {
		gb_printf_err("N64 SDK description %.*s: declares no n64tool, which writes the ROM\n", LIT(path));
		return false;
	}
	return true;
}

gb_internal bool n64_sdk_declares(N64SdkDescription const &description, N64Step step) {
	return description.tools[step].value.len > 0;
}

// Checks what the description requires, and the tool of each step the build runs unless -n64-pack runs it.
gb_internal bool n64_validate_sdk(N64SdkDescription const &description, N64BuildSettings const &settings) {
	String const &sdk_root = settings.sdk_root;
	bool valid = true;
	for (N64SdkWord const &file : description.require) {
		if (!gb_file_exists(alloc_cstring(temporary_allocator(), file.value)) || path_is_directory(file.value)) {
			gb_printf_err("N64 SDK %.*s is missing required file: %.*s\n", LIT(sdk_root), LIT(n64_sdk_display(file)));
			valid = false;
		}
	}
	N64Step unconditional_steps[] = {N64Step_n64sym, N64Step_n64elfcompress, N64Step_n64tool, N64Step_ed64romconfig};
	for (N64Step step : unconditional_steps) {
		if (!n64_sdk_declares(description, step) || n64_step_runs_pack(settings, step)) {
			continue;
		}
		if (!n64_sdk_tool_is_executable(description.tools[step].value)) {
			gb_printf_err("N64 SDK %.*s is missing required executable tool: %.*s\n",
			              LIT(sdk_root), LIT(n64_sdk_display(description.tools[step])));
			valid = false;
		}
	}
	if (description.names_gcc && description.gcc_runtime.len == 0) {
		gb_printf_err("N64 SDK %.*s needs exactly one GCC runtime: lib/gcc/mips64-elf/<version>/ with %s\n",
		              LIT(sdk_root), "crti.o, crtbegin.o, crtend.o, crtn.o and libgcc.a");
		valid = false;
	}
	if (!valid) {
		return false;
	}

	if (settings.dsos.count > 0) {
		if (settings.assets.len == 0) {
			gb_printf_err("-n64-dso requires -n64-assets, the directory its modules are built into\n");
			return false;
		}
		if (description.dso_linker_script.len == 0 || !gb_file_exists(alloc_cstring(temporary_allocator(), description.dso_linker_script))) {
			gb_printf_err("-n64-dso requires the SDK description to declare an existing dso-linker-script: %.*s\n", LIT(description.path));
			return false;
		}
		N64Step dso_steps[] = {N64Step_n64dso, N64Step_n64dso_extern, N64Step_n64dso_msym, N64Step_n64sym};
		for (N64Step step : dso_steps) {
			if (!n64_sdk_declares(description, step) || !n64_sdk_tool_is_executable(description.tools[step].value)) {
				gb_printf_err("-n64-dso requires the SDK description to declare an executable %s tool: %.*s\n",
				              n64_step_names[step], LIT(description.path));
				return false;
			}
		}
	}

	struct Optional { bool requested; char const *option; N64Step step; };
	bool header = settings.save_type.len > 0 || settings.rtc;
	char const *header_option = settings.save_type.len > 0 ? "-n64-save-type" : "-n64-rtc";
	for (String const &controller : settings.controllers) {
		if (!header && controller.len > 0) {
			header = true;
			header_option = "-n64-controllers";
		}
	}
	Optional optional[] = {
		{settings.assets.len > 0,   "-n64-assets",   N64Step_mkdfs},
		{settings.metadata.len > 0, "-n64-metadata", N64Step_n64metadata},
		{header,                    header_option,   N64Step_ed64romconfig},
	};
	for (Optional const &entry : optional) {
		if (!entry.requested) {
			continue;
		}
		if (!n64_sdk_declares(description, entry.step)) {
			gb_printf_err("%s requires the SDK description to declare a %s tool: %.*s\n",
			              entry.option, n64_step_names[entry.step], LIT(description.path));
			return false;
		}
		N64SdkWord const &tool = description.tools[entry.step];
		if (!n64_step_runs_pack(settings, entry.step) && !n64_sdk_tool_is_executable(tool.value)) {
			gb_printf_err("%s requires the executable N64 SDK tool %.*s in %.*s\n",
			              entry.option, LIT(n64_sdk_display(tool)), LIT(sdk_root));
			return false;
		}
	}
	return true;
}

// The ROM links with the LLVM fork's ld.lld and strips with its llvm-strip; n64sym runs its llvm-objdump and
// llvm-addr2line.
gb_internal bool n64_validate_llvm_rom_tools() {
	char const *tools[] = {"ld.lld", "llvm-strip", "llvm-objdump", "llvm-addr2line"};
	for (char const *name : tools) {
		if (!n64_sdk_tool_is_executable(n64_llvm_tool(name))) {
			gb_printf_err("N64 ROM builds require the LLVM fork's executable %s in '%.*s'; "
			              "set ODIN_N64_LLVM_BIN to the directory that holds it\n",
			              name, LIT(n64_llvm_bindir()));
			return false;
		}
	}
	return true;
}

gb_internal bool n64_prepare_build(N64PrepareBuildRequest const &request) {
	if (!request.is_n64_target) {
		if (request.n64_options_given) {
			gb_printf_err("N64 build options may only be used with -target:n64\n");
			return false;
		}
		return true;
	}
	if (!request.command_does_build) {
		return true;
	}
	if (!request.is_build_command) {
		gb_printf_err("-target:n64 build outputs currently support the build command only\n");
		return false;
	}
	if (request.build_mode != BuildMode_Executable && request.rom_options_given) {
		gb_printf_err("N64 ROM configuration options require executable ROM output\n");
		return false;
	}
	switch (request.build_mode) {
	case BuildMode_Object:
	case BuildMode_Assembly:
	case BuildMode_LLVM_IR:
		return true;
	case BuildMode_StaticLibrary:
	case BuildMode_DynamicLibrary:
		gb_printf_err("-target:n64 currently supports executable ROM, object, assembly, and LLVM IR output\n");
		return false;
	case BuildMode_Executable:
		break;
	}
#if defined(GB_SYSTEM_WINDOWS)
	gb_printf_err("The integrated N64 ROM build currently requires a POSIX host\n");
	return false;
#else
	if (request.lto_kind != LTO_None) {
		gb_printf_err("-target:n64 does not support LTO in the integrated N64 build\n");
		return false;
	}
	if (request.reloc_mode != RelocMode_Static) {
		gb_printf_err("-target:n64 executable builds require -reloc-mode:static\n");
		return false;
	}
	// -no-crt is allowed: the runtime then imports nothing from libc or libdragon and calls the embedder's hooks, and
	// the link takes only what the SDK description names, so a description without startup, finish or
	// system-libraries links no crt objects or C libraries.
	if (request.no_entry_point) {
		gb_printf_err("-target:n64 executable builds do not support -no-entry-point; the runtime's C-ABI main is the ROM's entry into Odin\n");
		return false;
	}
	if (request.linker_choice != Linker_Default) {
		gb_printf_err("-target:n64 executable builds do not support -linker; the LLVM fork's ld.lld links the ROM\n");
		return false;
	}
	if (request.print_linker_flags) {
		gb_printf_err("-print-linker-flags is not supported by the integrated N64 packaging pipeline; use -show-system-calls\n");
		return false;
	}
	if (request.settings.rtc &&
	    (request.settings.save_type == STR_LIT("eeprom4k") ||
	     request.settings.save_type == STR_LIT("eeprom16k"))) {
		gb_printf_err("-n64-rtc cannot be combined with -n64-save-type:%.*s; the N64 header format cannot use RTC with EEPROM\n",
		              LIT(request.settings.save_type));
		return false;
	}

	String sdk_root = request.settings.sdk_root;
	if (sdk_root.len == 0) {
		gb_printf_err("N64 SDK is not configured; use -n64-inst:<path>, set the N64_INST environment variable, or install the SDK at <odin root>/n64\n");
		return false;
	}
	bool packs = request.settings.pack.len > 0;
	N64SdkDescription description = {};
	if (!n64_load_sdk_description(request.settings, &description) || !n64_validate_sdk(description, request.settings) ||
	    !n64_validate_llvm_rom_tools()) {
		return false;
	}
	if (packs && !n64_sdk_tool_is_executable(request.settings.pack)) {
		gb_printf_err("-n64-pack must name an executable, got %.*s\n", LIT(request.settings.pack));
		return false;
	}
	return true;
#endif
}

#if !defined(GB_SYSTEM_WINDOWS)
gb_internal bool n64_remove_directory(String const &path) {
	return rmdir(alloc_cstring(temporary_allocator(), path)) == 0;
}

gb_internal bool n64_create_symlink(String const &source_path, String const &link_path) {
	return symlink(
		alloc_cstring(temporary_allocator(), source_path),
		alloc_cstring(temporary_allocator(), link_path)
	) == 0;
}

// A foreign import of a library the SDK description's link already names, such as "c", adds no input.
gb_internal bool n64_foreign_input_is_sdk_library(N64BuildRequest const &request, String const &input) {
	for (String const &library : request.sdk.sdk_libraries) {
		if (input == library) {
			return true;
		}
	}
	return false;
}

gb_internal bool n64_foreign_input_is_source(String const &input) {
	String extension = path_extension(input, false);
	return extension == "c" || extension == "cpp" || extension == "S";
}

// n64.mk assembles a .S source whose file name starts with "rsp" as RSP microcode, and any other .S for the VR4300.
gb_internal bool n64_foreign_input_is_rsp_source(String const &input) {
	return path_extension(input, false) == "S" && string_starts_with(remove_directory_from_path(input), STR_LIT("rsp"));
}

// The SDK description's tool that compiles a VR4300 source, as n64.mk's CC and CXX; without it clang compiles .c and .S.
gb_internal N64Step n64_source_compiler(String const &input) {
	return path_extension(input, false) == "cpp" ? N64Step_cxx : N64Step_cc;
}

// The tools that compile a .c, .cpp or .S source: the SDK description's cc or c++ with llvm-objcopy, or clang; RSP
// microcode needs clang, ld.lld and llvm-objcopy.
gb_internal bool n64_validate_source_tools(N64BuildRequest const &request, String const &input, char const *what) {
	bool rsp = n64_foreign_input_is_rsp_source(input);
	N64Step compiler = n64_source_compiler(input);
	bool gnu = !rsp && n64_sdk_declares(request.sdk, compiler);
	if (!rsp && compiler == N64Step_cxx && !gnu) {
		gb_printf_err("N64 %s %.*s requires the SDK description %.*s to declare a c++ tool\n",
		              what, LIT(input), LIT(request.sdk.path));
		return false;
	}
	if (gnu && !n64_sdk_tool_is_executable(request.sdk.tools[compiler].value)) {
		gb_printf_err("N64 %s %.*s requires the executable N64 SDK tool %.*s\n",
		              what, LIT(input), LIT(n64_sdk_display(request.sdk.tools[compiler])));
		return false;
	}
	char const *source_tools[] = {gnu ? "llvm-objcopy" : "clang"};
	char const *rsp_tools[] = {"clang", "ld.lld", "llvm-objcopy"};
	char const **tools = rsp ? rsp_tools : source_tools;
	isize tool_count = rsp ? gb_count_of(rsp_tools) : gb_count_of(source_tools);
	for (isize index = 0; index < tool_count; index += 1) {
		char const *tool = tools[index];
		if (!n64_sdk_tool_is_executable(n64_llvm_tool(tool))) {
			gb_printf_err("N64 %s %.*s requires the LLVM fork's executable %s in '%.*s'; "
			              "set ODIN_N64_LLVM_BIN to the directory that holds it\n",
			              rsp ? "RSP microcode" : what, LIT(input), tool, LIT(n64_llvm_bindir()));
			return false;
		}
	}
	return true;
}

// Pure validation, run before the intermediates directory exists so a
// rejected request leaves nothing behind in the output directory.
gb_internal bool n64_validate_link_inputs(N64BuildRequest const &request) {
	for (N64ForeignLibrary const &library : request.foreign_libraries) {
		for (String const &path : library.paths) {
			String input = string_trim_whitespace(path);
			if (n64_foreign_input_is_sdk_library(request, input)) {
				continue;
			}
			String extension = path_extension(input, false);
			if (extension.len == 0 && string_index_byte(input, '/') < 0) {
				gb_printf_err("N64 foreign import '%.*s' names a library that the SDK description %.*s does not declare with sdk-library\n",
				              LIT(input), LIT(request.sdk.path));
				return false;
			}
			bool source = n64_foreign_input_is_source(input);
			if (!source &&
			    !str_eq_ignore_case(extension, STR_LIT("o")) &&
			    !str_eq_ignore_case(extension, STR_LIT("a"))) {
				gb_printf_err("N64 foreign import input must be a static .o or .a file, or a .c, .cpp or .S source, got: %.*s\n", LIT(input));
				return false;
			}
			if (!gb_file_exists(alloc_cstring(temporary_allocator(), input))) {
				gb_printf_err("N64 foreign import input does not exist: %.*s\n", LIT(input));
				return false;
			}
			if (!source) {
				continue;
			}
			if (!n64_validate_source_tools(request, input, "foreign import source")) {
				return false;
			}
		}
	}
	for (N64Dso const &dso : request.settings.dsos) {
		if (dso.package.len > 0) {
			continue;
		}
		for (String const &source : dso.sources) {
			if (!n64_validate_source_tools(request, source, "DSO source")) {
				return false;
			}
		}
	}
	return true;
}

gb_internal bool n64_environment_key_is_filtered(char const *entry) {
	char const *equals = strchr(entry, '=');
	if (equals == nullptr) {
		return true;
	}
	isize key_length = equals-entry;
	// GCC reads the others to add include and library paths, find its own programs or write dependency files, and the
	// clang driver reads CCC_OVERRIDE_OPTIONS to edit its own command line.
	char const *exact_keys[] = {
		"PATH", "SHELL",
		"CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "OBJC_INCLUDE_PATH", "LIBRARY_PATH",
		"GCC_EXEC_PREFIX", "COMPILER_PATH", "DEPENDENCIES_OUTPUT", "SUNPRO_DEPENDENCIES",
		"CCC_OVERRIDE_OPTIONS",
	};
	for (char const *key : exact_keys) {
		isize length = cast(isize)strlen(key);
		if (key_length == length && memcmp(entry, key, length) == 0) {
			return true;
		}
	}
	return key_length >= 4 && memcmp(entry, "N64_", 4) == 0;
}

// extra_entry, when given, is appended after filtering. n64sym gets
// N64_INST=<sdk> this way because it finds objdump and addr2line through it.
gb_internal char **n64_sanitized_environment(char const *extra_entry = nullptr) {
	isize source_count = 0;
	while (environ[source_count] != nullptr) {
		source_count += 1;
	}
	char **environment = gb_alloc_array(temporary_allocator(), char *, source_count+4);
	isize destination_count = 0;
	for (isize index = 0; index < source_count; index += 1) {
		if (!n64_environment_key_is_filtered(environ[index])) {
			environment[destination_count++] = environ[index];
		}
	}
	environment[destination_count++] = cast(char *)"PATH=/usr/bin:/bin:/usr/sbin:/sbin";
	environment[destination_count++] = cast(char *)"SHELL=/bin/sh";
	if (extra_entry != nullptr) {
		environment[destination_count++] = cast(char *)extra_entry;
	}
	environment[destination_count] = nullptr;
	return environment;
}

// Spawns argv[0] with the given environment and waits. discard_stdout mirrors
// n64.mk's `>/dev/null` on mkdfs; working_dir (optional) is the child's cwd.
gb_internal i32 n64_spawn_and_wait(char const *const *arguments, char **environment, bool discard_stdout, char const *working_dir = nullptr) {
	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	if (discard_stdout) {
		posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
	}
	if (working_dir != nullptr) {
		// NetBSD has only POSIX 2024's posix_spawn_file_actions_addchdir. macOS 26
		// deprecates the _np name in favour of it, but older hosts and libcs lack it.
	#if defined(GB_SYSTEM_NETBSD)
		posix_spawn_file_actions_addchdir(&actions, working_dir);
	#else
	#pragma GCC diagnostic push
	#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
		posix_spawn_file_actions_addchdir_np(&actions, working_dir);
	#pragma GCC diagnostic pop
	#endif
	}
	pid_t pid = 0;
	int status = posix_spawn(&pid, arguments[0], &actions, nullptr, cast(char *const *)arguments, environment);
	posix_spawn_file_actions_destroy(&actions);
	if (status != 0) {
		gb_printf_err("Could not spawn N64 packaging subprocess %s: %s\n", arguments[0], strerror(status));
		return -1;
	}
	for (;;) {
		if (waitpid(pid, &status, 0) < 0) {
			gb_printf_err("Could not wait on N64 packaging subprocess: %s\n", strerror(errno));
			return -1;
		}
		if (WIFEXITED(status)) {
			return WEXITSTATUS(status);
		}
		if (WIFSIGNALED(status)) {
			gb_printf_err("N64 packaging subprocess terminated by signal %d\n", WTERMSIG(status));
			return 128+WTERMSIG(status);
		}
	}
}

gb_internal bool n64_remove_file_if_present(String const &path) {
	return unlink(alloc_cstring(temporary_allocator(), path)) == 0 || errno == ENOENT;
}

// ---- Packaging --------------------------------------------------------------
// Runs the commands libdragon's n64.mk runs for an `odin-n64.z64` goal
// (n64.mk:135-163, :221-240), spawning each tool directly. Intermediates keep
// n64.mk's basenames because `n64tool --toc` records each input's basename in
// the ROM. A libdragon bump that changes those recipes must be mirrored here.

struct N64Intermediates {
	String dir;
	String elf;
	String map;
	String sym;
	String stripped;
	String dfs;
	String rom_tmp;
	String sym_sdk;  // n64sym's N64_INST: bin/ links to llvm-objdump and llvm-addr2line
	String foreign;  // objects built from foreign .c, .cpp and .S sources; created on demand
	String dso;      // one directory per -n64-dso module, holding its linked ELF and map
	String externs;  // n64dso-extern's list of the symbols the modules import from the ROM
	String msym;     // n64dso-msym's table of the ROM's symbols the modules import
	String filled;   // the linker script with the sections chosen to fill its gap, for the second link
	String first_map; // the first link's map, from which the sections that fill the gap were chosen
};

typedef Array<char const *> N64Argv;

gb_internal void n64_arg(N64Argv *argv, String const &value) {
	array_add(argv, cast(char const *)alloc_cstring(permanent_allocator(), value));
}

gb_internal void n64_arg(N64Argv *argv, char const *value) {
	array_add(argv, value);
}

gb_internal String n64_sdk_path(N64BuildSettings const &settings, char const *relative_path) {
	return n64_path_join(permanent_allocator(), settings.sdk_root, make_string_c(relative_path));
}

// Starts argv with -n64-pack's `<pack> --n64-tool <step>` for a step it runs, else with the SDK description's tool.
gb_internal void n64_packaging_tool(N64Argv *argv, N64BuildRequest const &request, N64Step step) {
	if (n64_step_runs_pack(request.settings, step)) {
		n64_arg(argv, request.settings.pack); n64_arg(argv, "--n64-tool"); n64_arg(argv, n64_step_names[step]);
	} else {
		n64_arg(argv, request.sdk.tools[step].value);
	}
}

// -extra-linker-flags reaches the link driver as whitespace-separated words;
// unlike the shell-based linkers for other targets there is no quoting.
gb_internal void n64_add_words(N64Argv *argv, String const &words) {
	isize start = -1;
	for (isize index = 0; index <= words.len; index += 1) {
		bool space = index == words.len || gb_char_is_space(cast(char)words[index]);
		if (!space && start < 0) {
			start = index;
		} else if (space && start >= 0) {
			n64_arg(argv, substring(words, start, index));
			start = -1;
		}
	}
}

// Linker flags written for the GCC driver, -Wl,<flag>[,<flag>...], reach ld.lld as the flags they wrap; any other word
// reaches it as is.
gb_internal void n64_add_linker_words(N64Argv *argv, String const &words) {
	N64Argv split = {};
	array_init(&split, temporary_allocator());
	n64_add_words(&split, words);
	for (char const *word : split) {
		String text = make_string_c(word);
		if (!string_starts_with(text, STR_LIT("-Wl,"))) {
			n64_arg(argv, text);
			continue;
		}
		String rest = substring(text, 4, text.len);
		for (isize comma = string_index_byte(rest, ','); comma >= 0; comma = string_index_byte(rest, ',')) {
			n64_arg(argv, substring(rest, 0, comma));
			rest = substring(rest, comma+1, rest.len);
		}
		n64_arg(argv, rest);
	}
}

gb_internal i32 n64_run_tool(char const *label, N64Argv argv, char **environment, bool show_system_calls,
                             bool discard_stdout = false, char const *working_dir = nullptr) {
	if (show_system_calls) {
		gb_printf_err("[SYSTEM CALL] n64-%s\n", label);
		if (working_dir != nullptr) {
			gb_printf_err("(cd %s) ", working_dir);
		}
		for (char const *argument : argv) {
			gb_printf_err("%s ", argument);
		}
		gb_printf_err("\n\n");
	}
	array_add(&argv, cast(char const *)nullptr);
	i32 result = n64_spawn_and_wait(argv.data, environment, discard_stdout, working_dir);
	if (result != 0) {
		gb_printf_err("N64 packaging step '%s' failed with exit code %d\n", label, result);
	}
	return result;
}

// One fixed directory beside the output, named after it. Rebuilding the same
// output reuses it, and -keep-temp-files leaves the ELF at a predictable path.
gb_internal bool n64_init_intermediates(N64Intermediates *out, String const &output_filename, String const &output_name) {
	gbAllocator a = permanent_allocator();
	String directory = directory_from_path(output_filename);
	out->dir      = n64_path_join(a, directory, concatenate_strings(a, output_name, STR_LIT(".n64-build")));
	out->elf      = n64_path_join(a, out->dir, STR_LIT("odin-n64.elf"));
	out->map      = n64_path_join(a, out->dir, STR_LIT("odin-n64.map"));
	out->sym      = n64_path_join(a, out->dir, STR_LIT("odin-n64.elf.sym"));
	out->stripped = n64_path_join(a, out->dir, STR_LIT("odin-n64.elf.stripped"));
	out->dfs      = n64_path_join(a, out->dir, STR_LIT("odin-n64.dfs"));
	out->rom_tmp  = n64_path_join(a, out->dir, STR_LIT("odin-n64.z64.tmp"));
	out->sym_sdk  = n64_path_join(a, out->dir, STR_LIT("n64sym"));
	out->foreign  = n64_path_join(a, out->dir, STR_LIT("foreign"));
	out->dso      = n64_path_join(a, out->dir, STR_LIT("dso"));
	out->externs  = n64_path_join(a, out->dir, STR_LIT("odin-n64.externs"));
	out->msym     = n64_path_join(a, out->dir, STR_LIT("odin-n64.msym"));
	out->filled   = n64_path_join(a, out->dir, STR_LIT("odin-n64.ld"));
	out->first_map = n64_path_join(a, out->dir, STR_LIT("odin-n64.first.map"));
	char const *dir_c = alloc_cstring(temporary_allocator(), out->dir);
	if (mkdir(dir_c, 0755) != 0 && errno != EEXIST) {
		gb_printf_err("Failed to create N64 build directory %.*s: %s\n", LIT(out->dir), strerror(errno));
		return false;
	}
	return true;
}

// clang's flags for the VR4300 with GCC's o64 types. clang has no vr4300 CPU, so it targets mips3 as the RSP steps do,
// and like GCC and Odin code it reaches data of 8 bytes or less through $gp. GCC's stdint.h types follow its __*_TYPE__
// macros: int32_t is long and the fast 8- and 16-bit types are int there, so foreign C keeps the layout and format
// specifiers GCC code uses. Their limit, width and _C macros follow, so INT32_MAX and INT32_C(1) are long as PRId32
// expects.
gb_internal void n64_add_clang_target_flags(N64Argv *argv) {
	char const *flags[] = {
		"--target=mips64-elf", "-march=mips3", "-mabi=o64", "-mno-abicalls", "-fno-pic",
		"-U__INT32_TYPE__", "-D__INT32_TYPE__=long int", "-U__UINT32_TYPE__", "-D__UINT32_TYPE__=long unsigned int",
		"-U__INT_LEAST32_TYPE__", "-D__INT_LEAST32_TYPE__=long int",
		"-U__UINT_LEAST32_TYPE__", "-D__UINT_LEAST32_TYPE__=long unsigned int",
		"-U__INT_FAST8_TYPE__", "-D__INT_FAST8_TYPE__=int", "-U__UINT_FAST8_TYPE__", "-D__UINT_FAST8_TYPE__=unsigned int",
		"-U__INT_FAST16_TYPE__", "-D__INT_FAST16_TYPE__=int", "-U__UINT_FAST16_TYPE__", "-D__UINT_FAST16_TYPE__=unsigned int",
		"-U__CHAR32_TYPE__", "-D__CHAR32_TYPE__=long unsigned int", "-U__WINT_TYPE__", "-D__WINT_TYPE__=unsigned int",
		"-U__INT32_C", "-D__INT32_C(c)=c ## L", "-U__UINT32_C", "-D__UINT32_C(c)=c ## UL",
		"-U__INT32_MAX__", "-D__INT32_MAX__=0x7fffffffL", "-U__INT_LEAST32_MAX__", "-D__INT_LEAST32_MAX__=0x7fffffffL",
		"-U__UINT32_MAX__", "-D__UINT32_MAX__=0xffffffffUL", "-U__UINT_LEAST32_MAX__", "-D__UINT_LEAST32_MAX__=0xffffffffUL",
		"-U__INT_FAST8_MAX__", "-D__INT_FAST8_MAX__=0x7fffffff", "-U__INT_FAST16_MAX__", "-D__INT_FAST16_MAX__=0x7fffffff",
		"-U__UINT_FAST8_MAX__", "-D__UINT_FAST8_MAX__=0xffffffffU", "-U__UINT_FAST16_MAX__", "-D__UINT_FAST16_MAX__=0xffffffffU",
		"-U__INT_FAST8_WIDTH__", "-D__INT_FAST8_WIDTH__=32", "-U__INT_FAST16_WIDTH__", "-D__INT_FAST16_WIDTH__=32",
		"-U__WINT_MAX__", "-D__WINT_MAX__=0xffffffffU", "-U__WINT_MIN__", "-D__WINT_MIN__=0U",
	};
	for (char const *flag : flags) {
		n64_arg(argv, flag);
	}
}

// N64_C_AND_CXX_FLAGS (n64.mk:69-75) without -DLIBDRAGON_PREVIEW, with prefix_map in place of its -ffile-prefix-map.
// clang cannot honour -ftrapping-math on MIPS and warns about it, which -Werror would fail, so it is left out; the
// SDK's GCC (gnu) gets n64.mk's flags as they are.
gb_internal void n64_add_c_and_cxx_flags(N64Argv *argv, N64BuildSettings const &s, String const &prefix_map, bool gnu) {
	if (gnu) {
		n64_arg(argv, "-march=vr4300"); n64_arg(argv, "-mtune=vr4300"); n64_arg(argv, "-mabi=o64");
	} else {
		n64_add_clang_target_flags(argv);
	}
	n64_arg(argv, concatenate_strings(permanent_allocator(), STR_LIT("-I"), n64_sdk_path(s, "mips64-elf/include/newlib_overrides")));
	n64_arg(argv, concatenate_strings(permanent_allocator(), STR_LIT("-I"), n64_sdk_path(s, "mips64-elf/include")));
	n64_arg(argv, "-include"); n64_arg(argv, "ktls.h");
	n64_arg(argv, "-falign-functions=32"); n64_arg(argv, "-ffunction-sections"); n64_arg(argv, "-fdata-sections");
	n64_arg(argv, "-g"); n64_arg(argv, prefix_map);
	n64_arg(argv, "-ffast-math");
	if (gnu) {
		n64_arg(argv, "-ftrapping-math");
	}
	char const *flags[] = {
		"-fno-associative-math", "-DN64", "-O2",
		"-Wall", "-Werror", "-Wno-error=deprecated-declarations", "-fdiagnostics-color=always",
		"-Wno-error=unused-variable", "-Wno-error=unused-but-set-variable", "-Wno-error=unused-function",
		"-Wno-error=unused-parameter", "-Wno-error=unused-but-set-parameter", "-Wno-error=unused-label",
		"-Wno-error=unused-local-typedefs", "-Wno-error=unused-const-variable", "-ftrivial-auto-var-init=pattern",
	};
	for (char const *flag : flags) {
		n64_arg(argv, flag);
	}
}

// ---- Foreign sources --------------------------------------------------------
// A foreign import may name .c, .cpp and .S sources. Each one compiles into
// <intermediates>/foreign by n64.mk's $(BUILD_DIR)/%.o rule for its type, with
// N64_CFLAGS, N64_CXXFLAGS, N64_ASFLAGS or N64_RSPASFLAGS followed by -n64-cflags, and its
// object is linked in the source's place. LIBDRAGON_PREVIEW is n64.mk's 2.

// Quotes text as a GAS string: the file name of a .incbin, or a symbol name GAS takes with any characters.
gb_internal String n64_gas_string(String const &text) {
	gbString quoted = gb_string_make(permanent_allocator(), "\"");
	for (isize index = 0; index < text.len; index += 1) {
		if (text[index] == '"' || text[index] == '\\') {
			quoted = gb_string_appendc(quoted, "\\");
		}
		quoted = gb_string_append_length(quoted, &text.text[index], 1);
	}
	quoted = gb_string_appendc(quoted, "\"");
	return make_string(cast(u8 *)quoted, gb_string_length(quoted));
}

// Runs n64.mk's rsp*.S rule with the LLVM fork's tools: assemble the microcode, link it with misc/n64/rsp.lld.ld,
// then wrap its .text, .data and .meta as data objects.
// The wrapper .incbin's each section and assembles with VR4300 flags, so its object carries o64 flags.
gb_internal i32 n64_assemble_rsp(N64BuildRequest const &request, String const &source, String const &name,
                                 String const &object, String const &foreign_dir, char **env) {
	N64BuildSettings const &s = request.settings;
	bool show = request.show_system_calls;
	gbAllocator a = permanent_allocator();
	String stem = remove_extension_from_path(remove_directory_from_path(source));
	String base = n64_path_join(a, foreign_dir, name);
	String microcode_object = concatenate_strings(a, base, STR_LIT(".rsp.o"));
	char const *foreign_dir_c = alloc_cstring(a, foreign_dir);
	i32 result = 0;
	N64Argv argv = {};

	// N64_RSPASFLAGS, run from the source's directory like the C rule.
	array_init(&argv, a);
	n64_arg(&argv, n64_llvm_tool("clang"));
	n64_arg(&argv, "--target=mips-elf"); n64_arg(&argv, "-march=mips1"); n64_arg(&argv, "-mabi=32");
	n64_arg(&argv, "-mno-abicalls"); n64_arg(&argv, "-Wa,--fatal-warnings");
	n64_arg(&argv, concatenate_strings(a, STR_LIT("-I"), n64_sdk_path(s, "mips64-elf/include")));
	n64_arg(&argv, "-DLIBDRAGON_PREVIEW=2");
	n64_add_words(&argv, s.cflags);
	n64_arg(&argv, "-c");
	n64_arg(&argv, "-o"); n64_arg(&argv, microcode_object);
	n64_arg(&argv, remove_directory_from_path(source));
	result = n64_run_tool("rsp-as", argv, env, show, false, alloc_cstring(a, directory_from_path(source)));
	if (result != 0) return result;

	array_init(&argv, a);
	n64_arg(&argv, n64_llvm_tool("ld.lld"));
	n64_arg(&argv, "-T"); n64_arg(&argv, n64_path_join(a, odin_root_dir(), STR_LIT("misc/n64/rsp.lld.ld")));
	n64_arg(&argv, "--gc-sections");
	n64_arg(&argv, concatenate3_strings(a, STR_LIT("-Map="), base, STR_LIT(".map"))); n64_arg(&argv, "--cref");
	n64_arg(&argv, "-o"); n64_arg(&argv, concatenate_strings(a, base, STR_LIT(".elf")));
	n64_arg(&argv, microcode_object);
	result = n64_run_tool("rsp-ld", argv, env, show, false, foreign_dir_c);
	if (result != 0) return result;

	// The section binaries are written in the foreign directory, where the wrapper finds them by bare file name.
	char const *sections[] = {"text", "data", "meta"};
	gbString wrapper = gb_string_make(a, "");
	for (isize index = 0; index < 3; index += 1) {
		String section = make_string_c(sections[index]);
		String binary = concatenate_strings(a, concatenate3_strings(a, name, STR_LIT("."), section), STR_LIT(".bin"));
		array_init(&argv, a);
		n64_arg(&argv, n64_llvm_tool("llvm-objcopy"));
		n64_arg(&argv, "-O"); n64_arg(&argv, "binary");
		n64_arg(&argv, "-j"); n64_arg(&argv, concatenate_strings(a, STR_LIT("."), section));
		n64_arg(&argv, concatenate_strings(a, name, STR_LIT(".elf"))); n64_arg(&argv, binary);
		if (index == 2) {
			n64_arg(&argv, "--set-section-flags"); n64_arg(&argv, ".meta=alloc,load");
		}
		if ((result = n64_run_tool("rsp-objcopy", argv, env, show, false, foreign_dir_c)) != 0) return result;

		if (index == 2) {
			// Like n64.mk, give an overlay without metadata a one-byte .meta section.
			String binary_path = n64_path_join(a, foreign_dir, binary);
			char const *binary_c = alloc_cstring(a, binary_path);
			struct stat binary_stat = {};
			if (stat(binary_c, &binary_stat) == 0 && binary_stat.st_size == 0) {
				FILE *meta = fopen(binary_c, "wb");
				bool written = meta != nullptr && fputc(0, meta) != EOF;
				if (meta != nullptr && fclose(meta) != 0) {
					written = false;
				}
				if (!written) {
					gb_printf_err("Failed to write %.*s\n", LIT(binary_path));
					return 1;
				}
			}
		}

		// Each section starts 16-byte aligned in .data, as n64.mk's objcopy -I binary wrappers did.
		String target = concatenate3_strings(a, stem, STR_LIT("_"), section);
		String start = n64_gas_string(concatenate_strings(a, target, STR_LIT("_start")));
		String end = n64_gas_string(concatenate_strings(a, target, STR_LIT("_end")));
		String size = n64_gas_string(concatenate_strings(a, target, STR_LIT("_size")));
		String incbin = n64_gas_string(binary);
		wrapper = gb_string_append_fmt(wrapper,
			"\t.data\n\t.balign 16\n"
			"\t.globl %.*s\n%.*s:\n\t.incbin %.*s\n"
			"\t.globl %.*s\n%.*s:\n"
			"\t.globl %.*s\n\t.set %.*s, %.*s - %.*s\n",
			LIT(start), LIT(start), LIT(incbin), LIT(end), LIT(end), LIT(size), LIT(size), LIT(end), LIT(start));
	}

	String wrapper_name = concatenate_strings(a, name, STR_LIT(".wrapper.s"));
	String wrapper_path = n64_path_join(a, foreign_dir, wrapper_name);
	FILE *wrapper_file = fopen(alloc_cstring(a, wrapper_path), "wb");
	isize wrapper_length = gb_string_length(wrapper);
	bool written = wrapper_file != nullptr && cast(isize)fwrite(wrapper, 1, wrapper_length, wrapper_file) == wrapper_length;
	if (wrapper_file != nullptr && fclose(wrapper_file) != 0) {
		written = false;
	}
	if (!written) {
		gb_printf_err("Failed to write %.*s\n", LIT(wrapper_path));
		return 1;
	}
	// The VR4300 target flags without -n64-cflags, so the object carries the o64 flags of the code it links with.
	array_init(&argv, a);
	n64_arg(&argv, n64_llvm_tool("clang"));
	n64_arg(&argv, "-c");
	n64_arg(&argv, "--target=mips64-elf"); n64_arg(&argv, "-march=mips3"); n64_arg(&argv, "-mabi=o64");
	n64_arg(&argv, "-mno-abicalls"); n64_arg(&argv, "-Wa,--fatal-warnings");
	n64_arg(&argv, "-o"); n64_arg(&argv, object);
	n64_arg(&argv, wrapper_name);
	return n64_run_tool("rsp-wrap", argv, env, show, false, foreign_dir_c);
}

// Compiles a C, C++ or VR4300 assembly source from its own directory, as n64.mk does, so debug paths stay relative.
// The SDK description's cc or c++ tool compiles it when declared, and llvm-objcopy then rewrites the object, whose
// GNU as symbol table ld.lld rejects; otherwise the LLVM fork's clang compiles .c and .S.
gb_internal i32 n64_compile_source(N64BuildRequest const &request, String const &source, String const &object, char **env, bool dso = false) {
	N64BuildSettings const &s = request.settings;
	gbAllocator a = permanent_allocator();
	String directory = directory_from_path(source);
	String extension = path_extension(source, false);
	N64Step compiler = n64_source_compiler(source);
	bool gnu = n64_sdk_declares(request.sdk, compiler);
	N64Argv argv = {};
	array_init(&argv, a);
	n64_arg(&argv, gnu ? request.sdk.tools[compiler].value : n64_llvm_tool("clang"));
	n64_arg(&argv, "-c");
	if (extension == "c" || extension == "cpp") {
		// N64_CFLAGS or N64_CXXFLAGS. n64.mk maps "$(CURDIR)" to N64_BACKTRACE_FILE_PREFIX, which is empty by default.
		n64_add_c_and_cxx_flags(&argv, s, concatenate3_strings(a, STR_LIT("-ffile-prefix-map="), directory, STR_LIT("=")), gnu);
		n64_arg(&argv, "-DLIBDRAGON_PREVIEW=2"); n64_arg(&argv, extension == "c" ? "-std=gnu17" : "-std=gnu++17");
		if (dso) {
			// n64.mk's %.dso CFLAGS and CXXFLAGS.
			n64_arg(&argv, "-G"); n64_arg(&argv, "0"); n64_arg(&argv, "-DN64_DSO");
		}
	} else {
		// N64_ASFLAGS
		if (gnu) {
			n64_arg(&argv, "-mtune=vr4300"); n64_arg(&argv, "-march=vr4300"); n64_arg(&argv, "-mabi=o64");
		} else {
			n64_add_clang_target_flags(&argv);
		}
		n64_arg(&argv, "-Wa,--fatal-warnings");
		n64_arg(&argv, concatenate_strings(a, STR_LIT("-I"), n64_sdk_path(s, "mips64-elf/include")));
		n64_arg(&argv, "-DLIBDRAGON_PREVIEW=2");
	}
	n64_add_words(&argv, s.cflags);
	n64_arg(&argv, "-o"); n64_arg(&argv, object);
	n64_arg(&argv, remove_directory_from_path(source));
	i32 result = n64_run_tool(extension == "cpp" ? "cxx" : "cc", argv, env, request.show_system_calls, false, alloc_cstring(a, directory));
	if (result != 0 || !gnu) {
		return result;
	}
	array_init(&argv, a);
	n64_arg(&argv, n64_llvm_tool("llvm-objcopy")); n64_arg(&argv, object);
	return n64_run_tool("objcopy", argv, env, request.show_system_calls);
}

// Builds each foreign .c, .cpp and .S source and puts its object in the source's place in the request.
gb_internal i32 n64_compile_foreign_sources(N64BuildRequest *request, N64Intermediates const &files, char **env) {
	gbAllocator a = permanent_allocator();
	isize count = 0;
	for (N64ForeignLibrary &library : request->foreign_libraries) {
		Slice<String> paths = slice_make<String>(a, library.paths.count);
		for_array(path_index, library.paths) {
			String input = string_trim_whitespace(library.paths[path_index]);
			paths[path_index] = library.paths[path_index];
			if (n64_foreign_input_is_sdk_library(*request, input) || !n64_foreign_input_is_source(input)) {
				continue;
			}
			if (count == 0 && mkdir(alloc_cstring(a, files.foreign), 0755) != 0 && errno != EEXIST) {
				gb_printf_err("Failed to create N64 build directory %.*s: %s\n", LIT(files.foreign), strerror(errno));
				return 1;
			}
			// Numbered names keep two sources with the same file name apart.
			String stem = remove_extension_from_path(remove_directory_from_path(input));
			gbString numbered = gb_string_make(a, "");
			numbered = gb_string_append_fmt(numbered, "%td-%.*s", count, LIT(stem));
			String name = make_string_c(numbered);
			String object = concatenate_strings(a, n64_path_join(a, files.foreign, name), STR_LIT(".o"));
			count += 1;
			i32 result = n64_foreign_input_is_rsp_source(input)
				? n64_assemble_rsp(*request, input, name, object, files.foreign, env)
				: n64_compile_source(*request, input, object, env);
			if (result != 0) {
				return result;
			}
			paths[path_index] = object;
		}
		library.paths = paths;
	}
	return 0;
}

// n64sym runs $N64_INST/bin/mips64-elf-objdump and mips64-elf-addr2line, so it gets N64_INST naming a relative
// directory inside the intermediates whose bin holds llvm-objdump and llvm-addr2line under those names.
gb_internal bool n64_prepare_sym_facade(N64Intermediates const &files) {
	gbAllocator a = permanent_allocator();
	String sym_bin = n64_path_join(a, files.sym_sdk, STR_LIT("bin"));
	for (String const &directory : {files.sym_sdk, sym_bin}) {
		if (mkdir(alloc_cstring(a, directory), 0755) != 0 && errno != EEXIST) {
			gb_printf_err("Failed to create N64 build directory %.*s: %s\n", LIT(directory), strerror(errno));
			return false;
		}
	}
	for (auto const &tool : n64_sym_tools) {
		String link = n64_path_join(a, sym_bin, make_string_c(tool[0]));
		n64_remove_file_if_present(link);
		if (!n64_create_symlink(n64_llvm_tool(tool[1]), link)) {
			gb_printf_err("Failed to link %.*s -> %.*s for n64sym: %s\n", LIT(link), LIT(n64_llvm_tool(tool[1])), strerror(errno));
			return false;
		}
	}
	return true;
}

gb_internal bool n64_make_directories(String const &path) {
	for (isize index = 1; index <= path.len; index += 1) {
		if (index < path.len && path[index] != '/') {
			continue;
		}
		char const *prefix = alloc_cstring(temporary_allocator(), substring(path, 0, index));
		if (mkdir(prefix, 0755) != 0 && errno != EEXIST) {
			gb_printf_err("Failed to create directory %s: %s\n", prefix, strerror(errno));
			return false;
		}
	}
	return true;
}

// ---- DSO modules ------------------------------------------------------------
gb_internal bool n64_remove_tree(String const &path);

// The running compiler's executable, which builds Odin package modules. Falls back to the odin beside ODIN_ROOT.
gb_internal String n64_compiler_executable(void) {
	char buffer[4096] = {};
	isize length = 0;
#if defined(GB_SYSTEM_OSX)
	u32 size = gb_size_of(buffer);
	if (_NSGetExecutablePath(buffer, &size) == 0) {
		length = gb_strlen(buffer);
	}
#elif !defined(GB_SYSTEM_WINDOWS)
	char const *links[] = {"/proc/self/exe", "/proc/curproc/exe", "/proc/curproc/file"};
	for (char const *link : links) {
		ssize_t n = readlink(link, buffer, gb_size_of(buffer)-1);
		if (n > 0) {
			length = n;
			break;
		}
	}
#endif
	if (length > 0) {
		return path_to_full_path(permanent_allocator(), make_string(cast(u8 *)buffer, length));
	}
	return n64_path_join(permanent_allocator(), odin_root_dir(), STR_LIT("odin"));
}

// Builds an Odin package module's objects into directory with a second run of this compiler: an object build with no
// entry point and no $gp-relative data, carrying its own copy of the runtime, with the flags of this command line
// that n64_note_dso_odin_flag kept. Appends the objects it wrote, sorted, to objects.
gb_internal i32 n64_build_dso_package(N64BuildRequest const &request, N64Dso const &dso, String const &directory,
                                      Array<String> *objects, char **env) {
	gbAllocator a = permanent_allocator();
	if (!n64_remove_tree(directory) || (mkdir(alloc_cstring(a, directory), 0755) != 0 && errno != EEXIST)) {
		gb_printf_err("Failed to create N64 build directory %.*s: %s\n", LIT(directory), strerror(errno));
		return 1;
	}
	String stem = remove_extension_from_path(remove_directory_from_path(dso.name));
	N64Argv argv = {};
	array_init(&argv, a);
	n64_arg(&argv, request.settings.compiler);
	n64_arg(&argv, "build"); n64_arg(&argv, dso.package);
	n64_arg(&argv, "-target:n64"); n64_arg(&argv, "-build-mode:obj"); n64_arg(&argv, "-no-entry-point");
	n64_arg(&argv, "-n64-no-small-data");
	// Every -define reaches this build, so one that only the main program reads must not warn here, nor fail this
	// build under a forwarded -warnings-as-errors.
	n64_arg(&argv, "-ignore-unused-defineables");
	n64_arg(&argv, concatenate3_strings(a, STR_LIT("-out:"), n64_path_join(a, directory, stem), STR_LIT(".o")));
	for (String const &flag : request.settings.dso_odin_flags) {
		n64_arg(&argv, flag);
	}
	i32 result = n64_run_tool("dso-odin", argv, env, request.show_system_calls);
	if (result != 0) {
		return result;
	}
	Array<FileInfo> entries = {};
	if (read_directory(directory, &entries) != ReadDirectory_None) {
		gb_printf_err("Failed to read N64 build directory %.*s\n", LIT(directory));
		return 1;
	}
	isize first = objects->count;
	for (FileInfo const &entry : entries) {
		if (!entry.is_dir && path_extension(entry.fullpath, false) == "o") {
			array_add(objects, copy_string(a, entry.fullpath));
		}
	}
	if (objects->count == first) {
		gb_printf_err("The Odin build of -n64-dso module %.*s wrote no objects into %.*s\n", LIT(dso.name), LIT(directory));
		return 1;
	}
	gb_sort_array(objects->data + first, objects->count - first, string_cmp);
	return 0;
}

// Each -n64-dso module builds as n64.mk's %.dso rule does: its sources compile with N64_CFLAGS -G 0 -DN64_DSO (or
// N64_CXXFLAGS, or N64_ASFLAGS), or an Odin package builds as n64_build_dso_package describes, ld.lld links them with N64_DSOLDFLAGS, n64dso writes <name> into -n64-assets and
// n64sym writes <name>.sym beside it. ld.lld takes --omagic for GNU ld's --nmagic: both give n64dso the single load
// segment it needs, which ld.lld's --nmagic does not. n64dso-extern then lists what the modules import, for the ROM's
// link (-T) and for n64dso-msym.
gb_internal i32 n64_build_dsos(N64BuildRequest const &request, N64Intermediates const &files, char **env) {
	N64BuildSettings const &s = request.settings;
	if (s.dsos.count == 0) {
		return 0;
	}
	bool show = request.show_system_calls;
	gbAllocator a = permanent_allocator();
	for (String const &directory : {files.foreign, files.dso}) {
		if (mkdir(alloc_cstring(a, directory), 0755) != 0 && errno != EEXIST) {
			gb_printf_err("Failed to create N64 build directory %.*s: %s\n", LIT(directory), strerror(errno));
			return 1;
		}
	}
	if (!n64_prepare_sym_facade(files)) {
		return 1;
	}
	i32 result = 0;
	N64Argv argv = {};
	Array<String> modules = {};
	array_init(&modules, a);
	for_array(index, s.dsos) {
		N64Dso const &dso = s.dsos[index];
		String stem = remove_extension_from_path(remove_directory_from_path(dso.name));
		gbString numbered = gb_string_make(a, "");
		numbered = gb_string_append_fmt(numbered, "%td", index);
		String module_dir = n64_path_join(a, files.dso, make_string_c(numbered));
		if (mkdir(alloc_cstring(a, module_dir), 0755) != 0 && errno != EEXIST) {
			gb_printf_err("Failed to create N64 build directory %.*s: %s\n", LIT(module_dir), strerror(errno));
			return 1;
		}
		Array<String> objects = {};
		array_init(&objects, a);
		if (dso.package.len > 0) {
			String odin_dir = n64_path_join(a, module_dir, STR_LIT("odin"));
			if ((result = n64_build_dso_package(request, dso, odin_dir, &objects, env)) != 0) return result;
		}
		for_array(source_index, dso.sources) {
			if (dso.package.len > 0) {
				break;
			}
			String source = dso.sources[source_index];
			gbString name = gb_string_make(a, "");
			name = gb_string_append_fmt(name, "dso%td-%td-%.*s.o", index, source_index,
			                            LIT(remove_extension_from_path(remove_directory_from_path(source))));
			String object = n64_path_join(a, files.foreign, make_string_c(name));
			if ((result = n64_compile_source(request, source, object, env, true)) != 0) return result;
			array_add(&objects, object);
		}

		String elf = n64_path_join(a, module_dir, concatenate_strings(a, stem, STR_LIT(".elf")));
		array_init(&argv, a);
		n64_arg(&argv, n64_llvm_tool("ld.lld"));
		n64_arg(&argv, "-EB"); n64_arg(&argv, "--emit-relocs"); n64_arg(&argv, "--unresolved-symbols=ignore-all");
		n64_arg(&argv, "--omagic"); n64_arg(&argv, concatenate_strings(a, STR_LIT("-T"), request.sdk.dso_linker_script));
		n64_arg(&argv, concatenate3_strings(a, STR_LIT("-Map="), n64_path_join(a, module_dir, stem), STR_LIT(".map")));
		n64_arg(&argv, "-o"); n64_arg(&argv, elf);
		for (String const &object : objects) {
			n64_arg(&argv, object);
		}
		if ((result = n64_run_tool("dso-link", argv, env, show)) != 0) return result;

		String output = n64_path_join(a, s.assets, dso.name);
		String output_dir = directory_from_path(output);
		if (!n64_make_directories(output_dir)) {
			return 1;
		}
		array_init(&argv, a);
		n64_arg(&argv, request.sdk.tools[N64Step_n64dso].value);
		// n64dso stores the ELF path it is given in the module (src_elf_path), so it runs in the intermediates
		// directory and gets the path below it: the module is then the same wherever the build lives.
		String relative_elf = n64_path_join(a, n64_path_join(a, STR_LIT("dso"), make_string_c(numbered)),
		                                    concatenate_strings(a, stem, STR_LIT(".elf")));
		n64_arg(&argv, "-o"); n64_arg(&argv, output_dir); n64_arg(&argv, "-c"); n64_arg(&argv, "1");
		n64_arg(&argv, relative_elf);
		if ((result = n64_run_tool("n64dso", argv, env, show, false, alloc_cstring(a, files.dir))) != 0) return result;

		array_init(&argv, a);
		n64_arg(&argv, request.sdk.tools[N64Step_n64sym].value); n64_arg(&argv, "--all");
		n64_arg(&argv, elf); n64_arg(&argv, concatenate_strings(a, output, STR_LIT(".sym")));
		result = n64_run_tool("dso-sym", argv, n64_sanitized_environment("N64_INST=n64sym"), show, false, alloc_cstring(a, files.dir));
		if (result != 0) return result;
		array_add(&modules, output);
	}

	array_init(&argv, a);
	n64_arg(&argv, request.sdk.tools[N64Step_n64dso_extern].value);
	n64_arg(&argv, "-o"); n64_arg(&argv, files.externs);
	for (String const &module : modules) {
		n64_arg(&argv, module);
	}
	return n64_run_tool("dso-extern", argv, env, show);
}

// Removes a directory of files and of directories of files.
gb_internal bool n64_remove_tree(String const &path) {
	Array<FileInfo> entries = {};
	ReadDirectoryError error = read_directory(path, &entries);
	if (error == ReadDirectory_Empty) {
		return n64_remove_directory(path);
	}
	if (error != ReadDirectory_None) {
		return errno == ENOENT || !path_is_directory(path);
	}
	bool clean = true;
	for (FileInfo const &entry : entries) {
		clean = (entry.is_dir ? n64_remove_tree(entry.fullpath) : n64_remove_file_if_present(entry.fullpath)) && clean;
	}
	return n64_remove_directory(path) && clean;
}

// A ROM linker script may leave a gap for the link to fill with code. Four symbol assignments mark it:
// `__odin_n64_fill = .;` where the gap starts, `__odin_n64_fill_end = .;` where it ends, and `__odin_n64_fill_from = .;`
// and `__odin_n64_fill_to = .;` around the input sections the gap may take. The first link places the script as written;
// from its map, the sections between from and to that fit the gap, largest first, are named one by one after
// `__odin_n64_fill = .;` in a copy of the script, and a second link places them there. The gap must end at an address
// that does not depend on what precedes it, such as an alignment, so the second link leaves it where the first did.
gb_global String const n64_fill_marker = STR_LIT("__odin_n64_fill = .;");

struct N64MapEntry {
	u64 address;
	u64 size;
	u64 align;
	isize indent;
	String text;
};

struct N64FillCandidate {
	String section;
	u64 size;
	u64 align;
	isize order;
};

gb_internal bool n64_parse_number(String text, u64 base, u64 *value) {
	text = string_trim_whitespace(text);
	if (text.len == 0) return false;
	u64 result = 0;
	for (isize i = 0; i < text.len; i++) {
		u8 c = text[i];
		u64 digit = c >= '0' && c <= '9' ? u64(c - '0') : c >= 'a' && c <= 'f' ? u64(c - 'a' + 10) : base;
		if (digit >= base) return false;
		result = result * base + digit;
	}
	*value = result;
	return true;
}

// ld.lld writes each line of a 32-bit map as "%8x %8x %8x %5u " (VMA, LMA, size, alignment), then the entry, indented 8
// spaces for an input section or assignment inside an output section.
gb_internal bool n64_map_entry(String line, N64MapEntry *entry) {
	isize const column = 33;
	if (line.len <= column) return false;
	u64 lma = 0;
	if (!n64_parse_number(substring(line, 0, 8), 16, &entry->address) || !n64_parse_number(substring(line, 9, 17), 16, &lma) ||
	    !n64_parse_number(substring(line, 18, 26), 16, &entry->size) || !n64_parse_number(substring(line, 27, 32), 10, &entry->align)) {
		return false;
	}
	String rest = substring(line, column, line.len);
	isize indent = 0;
	while (indent < rest.len && rest[indent] == ' ') indent++;
	entry->indent = indent;
	entry->text = string_trim_whitespace(substring(rest, indent, rest.len));
	return true;
}

gb_internal isize n64_index_of(String const &haystack, String const &needle) {
	for (isize i = 0; i + needle.len <= haystack.len; i++) {
		if (substring(haystack, i, i + needle.len) == needle) return i;
	}
	return -1;
}

// The section of an input-section entry "file:(section)".
gb_internal bool n64_map_input_section(N64MapEntry const &entry, String *section) {
	isize open = n64_index_of(entry.text, STR_LIT(":("));
	if (entry.indent != 8 || open < 0 || entry.text[entry.text.len - 1] != ')') return false;
	*section = substring(entry.text, open + 2, entry.text.len - 1);
	return section->len > 0;
}

// A chosen section is named in a quoted pattern with its glob characters escaped, which ld.lld matches exactly, so only
// a quote or a control byte in its name keeps it out.
gb_internal bool n64_fill_can_name(String const &section) {
	for (isize i = 0; i < section.len; i++) {
		u8 c = section[i];
		if (c < ' ' || c == 0x7f || c == '"') return false;
	}
	return true;
}

gb_internal int n64_fill_candidate_cmp(void const *a, void const *b) {
	N64FillCandidate const *x = cast(N64FillCandidate const *)a;
	N64FillCandidate const *y = cast(N64FillCandidate const *)b;
	if (x->size != y->size) return x->size > y->size ? -1 : 1;
	return x->order < y->order ? -1 : x->order > y->order ? 1 : 0;
}

gb_internal bool n64_read_text(String const &path, String *text) {
	gbFileContents contents = gb_file_read_contents(permanent_allocator(), false, alloc_cstring(temporary_allocator(), path));
	if (contents.data == nullptr) return false;
	*text = make_string(cast(u8 *)contents.data, contents.size);
	return true;
}

gb_internal bool n64_next_line(String *text, String *line) {
	if (text->len == 0) return false;
	isize newline = string_index_byte(*text, '\n');
	*line = newline < 0 ? *text : substring(*text, 0, newline);
	*text = newline < 0 ? String{} : substring(*text, newline + 1, text->len);
	return true;
}

gb_internal bool n64_map_fill_symbols(String map, u64 symbols[4]) {
	String const names[4] = {STR_LIT("__odin_n64_fill = ."), STR_LIT("__odin_n64_fill_end = ."),
	                         STR_LIT("__odin_n64_fill_from = ."), STR_LIT("__odin_n64_fill_to = .")};
	bool found[4] = {};
	String line = {};
	while (n64_next_line(&map, &line)) {
		N64MapEntry entry = {};
		if (!n64_map_entry(line, &entry) || entry.indent != 8) continue;
		for (isize i = 0; i < 4; i++) {
			if (entry.text == names[i]) { symbols[i] = entry.address; found[i] = true; }
		}
	}
	return found[0] && found[1] && found[2] && found[3];
}

struct N64FillChoice {
	String section;
	u64 address;
};

// The sections the gap takes, in placement order, each with the address the second link must give it.
gb_internal Array<N64FillChoice> n64_fill_choices(String map, u64 const symbols[4]) {
	gbAllocator a = permanent_allocator();
	u64 start = symbols[0], end = symbols[1], from = symbols[2], to = symbols[3];
	StringMap<isize> names = {};
	string_map_init(&names);
	defer (string_map_destroy(&names));
	Array<N64FillCandidate> candidates = {};
	array_init(&candidates, a);
	isize order = 0;
	String line = {};
	while (n64_next_line(&map, &line)) {
		N64MapEntry entry = {};
		String section = {};
		if (!n64_map_entry(line, &entry) || !n64_map_input_section(entry, &section)) continue;
		isize *count = string_map_get(&names, section);
		string_map_set(&names, section, count != nullptr ? *count + 1 : 1);
		if (entry.size > 0 && entry.address >= from && entry.address < to && n64_fill_can_name(section)) {
			array_add(&candidates, N64FillCandidate{section, entry.size, gb_max(entry.align, cast(u64)1), order++});
		}
	}
	array_sort(candidates, n64_fill_candidate_cmp);
	Array<N64FillChoice> choices = {};
	array_init(&choices, a);
	u64 at = start;
	for (N64FillCandidate const &candidate : candidates) {
		if (*string_map_get(&names, candidate.section) != 1) continue;
		u64 placed = (at + candidate.align - 1) & ~(candidate.align - 1);
		if (placed + candidate.size > end) continue;
		at = placed + candidate.size;
		array_add(&choices, N64FillChoice{candidate.section, placed});
	}
	return choices;
}

gb_internal String n64_fill_descriptions(Array<N64FillChoice> const &choices) {
	gbString descriptions = gb_string_make(permanent_allocator(), "");
	for (N64FillChoice const &choice : choices) {
		descriptions = gb_string_appendc(descriptions, "\n        *(\"");
		for (isize i = 0; i < choice.section.len; i++) {
			u8 c = choice.section[i];
			if (c == '*' || c == '?' || c == '[' || c == ']' || c == '\\') descriptions = gb_string_appendc(descriptions, "\\");
			descriptions = gb_string_append_length(descriptions, &c, 1);
		}
		descriptions = gb_string_appendc(descriptions, "\")");
	}
	return make_string(cast(u8 *)descriptions, gb_string_length(descriptions));
}

gb_internal bool n64_fill_placed(String map, Array<N64FillChoice> const &choices) {
	StringMap<u64> wanted = {};
	string_map_init(&wanted);
	defer (string_map_destroy(&wanted));
	for (N64FillChoice const &choice : choices) {
		string_map_set(&wanted, choice.section, choice.address);
	}
	isize placed = 0;
	String line = {};
	while (n64_next_line(&map, &line)) {
		N64MapEntry entry = {};
		String section = {};
		if (!n64_map_entry(line, &entry) || !n64_map_input_section(entry, &section)) continue;
		u64 *address = string_map_get(&wanted, section);
		if (address == nullptr) continue;
		if (*address != entry.address) return false;
		placed++;
	}
	return placed == choices.count;
}

// ld.lld looks for -T's script as given, then in each -L directory.
gb_internal String n64_resolved_linker_script(N64SdkDescription const &sdk) {
	if (gb_file_exists(alloc_cstring(temporary_allocator(), sdk.linker_script)) || (sdk.linker_script.len > 0 && sdk.linker_script[0] == '/')) {
		return sdk.linker_script;
	}
	for (String const &directory : sdk.library_dirs) {
		String path = n64_path_join(permanent_allocator(), directory, sdk.linker_script);
		if (gb_file_exists(alloc_cstring(temporary_allocator(), path))) return path;
	}
	return sdk.linker_script;
}

gb_internal i32 n64_link_elf_with(N64BuildRequest *request, N64Intermediates const &files, char **env, String const &script);

gb_internal i32 n64_link_elf(N64BuildRequest *request, N64Intermediates const &files, char **env) {
	// Compiler object paths come from a hash map whose order is not stable
	// between runs; sort them so the link, and so the ROM, is reproducible.
	array_sort(request->object_paths, string_cmp);

	if (!n64_remove_file_if_present(files.filled) || !n64_remove_file_if_present(files.first_map)) return 1;
	String script_path = n64_resolved_linker_script(request->sdk);
	String script = {};
	isize marker = n64_read_text(script_path, &script) ? n64_index_of(script, n64_fill_marker) : -1;
	if (marker >= 0 && n64_index_of(substring(script, marker + n64_fill_marker.len, script.len), n64_fill_marker) >= 0) {
		gb_printf_err("The linker script %.*s marks more than one gap with __odin_n64_fill = .;\n", LIT(script_path));
		return 1;
	}
	i32 result = n64_link_elf_with(request, files, env, request->sdk.linker_script);
	if (result != 0 || marker < 0) return result;

	String map = {};
	u64 first[4] = {};
	if (!n64_read_text(files.map, &map) || !n64_map_fill_symbols(map, first)) {
		gb_printf_err("The linker script %.*s marks a gap to fill, but the link map %.*s lacks __odin_n64_fill, __odin_n64_fill_end, __odin_n64_fill_from or __odin_n64_fill_to inside an output section\n",
		              LIT(script_path), LIT(files.map));
		return 1;
	}
	Array<N64FillChoice> choices = n64_fill_choices(map, first);
	if (choices.count == 0) return 0;
	if (rename(alloc_cstring(temporary_allocator(), files.map), alloc_cstring(temporary_allocator(), files.first_map)) != 0) {
		gb_printf_err("Failed to keep the first link map as %.*s: %s\n", LIT(files.first_map), strerror(errno));
		return 1;
	}
	marker += n64_fill_marker.len;
	String filled = concatenate3_strings(permanent_allocator(), substring(script, 0, marker), n64_fill_descriptions(choices), substring(script, marker, script.len));
	FILE *filled_file = fopen(alloc_cstring(temporary_allocator(), files.filled), "wb");
	bool written = filled_file != nullptr && fwrite(filled.text, 1, filled.len, filled_file) == cast(usize)filled.len;
	if (filled_file != nullptr && fclose(filled_file) != 0) written = false;
	if (!written) {
		gb_printf_err("Failed to write %.*s\n", LIT(files.filled));
		return 1;
	}
	result = n64_link_elf_with(request, files, env, files.filled);
	if (result != 0) return result;
	u64 second[4] = {};
	if (!n64_read_text(files.map, &map) || !n64_map_fill_symbols(map, second)) {
		gb_printf_err("The second link map %.*s lacks the gap's symbols\n", LIT(files.map));
		return 1;
	}
	if (second[1] != first[1]) {
		gb_printf_err("Filling the gap in %.*s moved its end from %#llx to %#llx; the end must not depend on what precedes it\n",
		              LIT(script_path), cast(unsigned long long)first[1], cast(unsigned long long)second[1]);
		return 1;
	}
	if (!n64_fill_placed(map, choices)) {
		gb_printf_err("The second link did not place the sections chosen for the gap in %.*s where %.*s left room for them; "
		              "nothing may sit between __odin_n64_fill and __odin_n64_fill_end\n", LIT(script_path), LIT(files.first_map));
		return 1;
	}
	return 0;
}

gb_internal i32 n64_link_elf_with(N64BuildRequest *request, N64Intermediates const &files, char **env, String const &script) {
	N64SdkDescription const &sdk = request->sdk;
	gbAllocator a = permanent_allocator();
	N64Argv argv = {};
	array_init(&argv, a);
	// The link mips64-elf-g++ drove for libdragon (collect2 with n64.mk's N64_LDFLAGS), with the SDK description's
	// startup objects, libraries and linker script in the places the driver put libdragon's.
	n64_arg(&argv, n64_llvm_tool("ld.lld"));
	n64_arg(&argv, "-EB");
	n64_arg(&argv, "-o"); n64_arg(&argv, files.elf);
	for (String const &object : sdk.startup) {
		n64_arg(&argv, object);
	}
	for (String const &directory : sdk.library_dirs) {
		n64_arg(&argv, concatenate_strings(a, STR_LIT("-L"), directory));
	}
	for (String const &object : request->object_paths) {
		n64_arg(&argv, object);
	}
	for (N64ForeignLibrary const &library : request->foreign_libraries) {
		for (String const &path : library.paths) {
			String input = string_trim_whitespace(path);
			if (!n64_foreign_input_is_sdk_library(*request, input)) {
				n64_arg(&argv, input);
			}
		}
	}
	for (String const &library : sdk.libraries) {
		n64_arg(&argv, library);
	}
	n64_arg(&argv, concatenate_strings(a, STR_LIT("-T"), script));
	for (String const &flag : sdk.link_flags) {
		n64_arg(&argv, flag);
	}
	if (request->settings.dsos.count > 0) {
		n64_arg(&argv, concatenate_strings(a, STR_LIT("-T"), files.externs));
	}
	n64_arg(&argv, concatenate_strings(a, STR_LIT("-Map="), files.map));
	n64_arg(&argv, "--cref");
	n64_add_linker_words(&argv, request->extra_linker_flags);
	for (N64ForeignLibrary const &library : request->foreign_libraries) {
		n64_add_linker_words(&argv, library.extra_linker_flags);
	}
	for (String const &library : sdk.system_libraries) {
		n64_arg(&argv, library);
	}
	for (String const &object : sdk.finish) {
		n64_arg(&argv, object);
	}
	return n64_run_tool("link", argv, env, request->show_system_calls);
}

gb_internal i32 n64_build_rom_from_elf(N64BuildRequest const &request, N64Intermediates const &files, char **env) {
	N64BuildSettings const &s = request.settings;
	bool show = request.show_system_calls;
	gbAllocator a = permanent_allocator();
	i32 result = 0;
	N64Argv argv = {};

	// n64sym --all elf elf.sym, with n64_prepare_sym_facade's N64_INST
	bool symbols = n64_sdk_declares(request.sdk, N64Step_n64sym);
	if (symbols) {
		if (!n64_prepare_sym_facade(files)) {
			return 1;
		}
		array_init(&argv, a);
		n64_arg(&argv, request.sdk.tools[N64Step_n64sym].value); n64_arg(&argv, "--all");
		n64_arg(&argv, "odin-n64.elf"); n64_arg(&argv, "odin-n64.elf.sym");
		result = n64_run_tool("sym", argv, n64_sanitized_environment("N64_INST=n64sym"), show, false, alloc_cstring(a, files.dir));
		if (result != 0) return result;
	}

	// n64dso-msym -e externs elf msym. It runs $N64_INST/bin/mips64-elf-readelf, whose columns it parses, so it gets the
	// SDK root as N64_INST.
	if (s.dsos.count > 0) {
		array_init(&argv, a);
		n64_arg(&argv, request.sdk.tools[N64Step_n64dso_msym].value);
		n64_arg(&argv, "-e"); n64_arg(&argv, files.externs); n64_arg(&argv, files.elf); n64_arg(&argv, files.msym);
		char const *sdk_entry = alloc_cstring(a, concatenate_strings(a, STR_LIT("N64_INST="), s.sdk_root));
		if ((result = n64_run_tool("dso-msym", argv, n64_sanitized_environment(sdk_entry), show)) != 0) return result;
	}

	// cp elf elf.stripped; strip -s elf.stripped
	if (!gb_file_copy(alloc_cstring(a, files.elf), alloc_cstring(a, files.stripped), false)) {
		gb_printf_err("Failed to copy %.*s to %.*s\n", LIT(files.elf), LIT(files.stripped));
		return 1;
	}
	array_init(&argv, a);
	n64_arg(&argv, n64_llvm_tool("llvm-strip")); n64_arg(&argv, "-s"); n64_arg(&argv, files.stripped);
	if ((result = n64_run_tool("strip", argv, env, show)) != 0) return result;

	// n64elfcompress -o <dir>/ -c 1 elf.stripped   (rewrites the file in place)
	if (n64_sdk_declares(request.sdk, N64Step_n64elfcompress)) {
		array_init(&argv, a);
		n64_packaging_tool(&argv, request, N64Step_n64elfcompress);
		n64_arg(&argv, "-o"); n64_arg(&argv, concatenate_strings(a, files.dir, STR_LIT("/")));
		n64_arg(&argv, "-c"); n64_arg(&argv, "1"); n64_arg(&argv, files.stripped);
		if ((result = n64_run_tool("elfcompress", argv, env, show)) != 0) return result;
	}

	// mkdfs dfs <assets> >/dev/null
	if (s.assets.len > 0) {
		array_init(&argv, a);
		n64_packaging_tool(&argv, request, N64Step_mkdfs); n64_arg(&argv, files.dfs); n64_arg(&argv, s.assets);
		if ((result = n64_run_tool("mkdfs", argv, env, show, true)) != 0) return result;
	}

	// n64tool N64_TOOLFLAGS --output z64.tmp --align 256 stripped sym [dfs] N64_TOOLFILES
	String title = s.title.len > 0 ? s.title : n64_sanitized_rom_title(request.output_name);
	n64_remove_file_if_present(files.rom_tmp);
	array_init(&argv, a);
	n64_packaging_tool(&argv, request, N64Step_n64tool);
	n64_arg(&argv, "--toc"); n64_arg(&argv, "--title"); n64_arg(&argv, title);
	n64_arg(&argv, "--category"); n64_arg(&argv, "N");
	if (s.region.len > 0) { n64_arg(&argv, "--region"); n64_arg(&argv, s.region); }
	if (s.metadata.len > 0) {
		// n64.mk requests --padding 0 so n64metadata pads; n64tool needs a unit suffix.
		n64_arg(&argv, "--padding"); n64_arg(&argv, "0B");
	}
	n64_arg(&argv, "--output"); n64_arg(&argv, files.rom_tmp);
	n64_arg(&argv, "--align"); n64_arg(&argv, "256"); n64_arg(&argv, files.stripped);
	if (n64_sdk_declares(request.sdk, N64Step_n64sym)) {
		n64_arg(&argv, files.sym);
	}
	if (s.assets.len > 0) {
		n64_arg(&argv, files.dfs);
	}
	if (s.dsos.count > 0) {
		n64_arg(&argv, files.msym);
	}
	// The SDK description's rom-files, as libdragon's N64_TOOLFILES = $(wildcard <sdk>/mips64-elf/include/*.version),
	// sorted like make's glob.
	Array<FileInfo> include_files = {};
	Array<String> version_files = {};
	array_init(&version_files, a);
	if (request.sdk.rom_files_dir.len > 0 && read_directory(request.sdk.rom_files_dir, &include_files) == ReadDirectory_None) {
		for (FileInfo const &file : include_files) {
			if (!file.is_dir && string_ends_with(file.name, request.sdk.rom_files_suffix)) {
				array_add(&version_files, file.fullpath);
			}
		}
	}
	array_sort(version_files, string_cmp);
	for (String const &path : version_files) {
		n64_arg(&argv, path);
	}
	if ((result = n64_run_tool("n64tool", argv, env, show)) != 0) return result;

	// ed64romconfig N64_ED64ROMCONFIGFLAGS z64.tmp (runs whenever the SDK declares it: --regionfree is a default)
	if (n64_sdk_declares(request.sdk, N64Step_ed64romconfig)) {
		array_init(&argv, a);
		n64_packaging_tool(&argv, request, N64Step_ed64romconfig);
		if (s.save_type.len > 0) { n64_arg(&argv, "--savetype"); n64_arg(&argv, s.save_type); }
		if (s.rtc) { n64_arg(&argv, "--rtc"); }
		n64_arg(&argv, "--regionfree");
		char const *controller_flags[4] = {"--controller1", "--controller2", "--controller3", "--controller4"};
		for (isize index = 0; index < 4; index += 1) {
			if (s.controllers[index].len > 0) {
				n64_arg(&argv, controller_flags[index]); n64_arg(&argv, s.controllers[index]);
			}
		}
		n64_arg(&argv, files.rom_tmp);
		if ((result = n64_run_tool("ed64romconfig", argv, env, show)) != 0) return result;
	}

	// n64metadata [-v] z64.tmp ini   (companion files resolve against the INI's own directory)
	if (s.metadata.len > 0) {
		array_init(&argv, a);
		n64_packaging_tool(&argv, request, N64Step_n64metadata);
		if (show) { n64_arg(&argv, "-v"); }
		n64_arg(&argv, files.rom_tmp); n64_arg(&argv, s.metadata);
		if ((result = n64_run_tool("n64metadata", argv, env, show)) != 0) return result;
	}
	return 0;
}

gb_internal N64BuildResult n64_package_rom(N64BuildRequest request) {
	if (!n64_load_sdk_description(request.settings, &request.sdk) || !n64_validate_link_inputs(request)) {
		return {1, {}};
	}
	N64Intermediates files = {};
	if (!n64_init_intermediates(&files, request.output_filename, request.output_name)) {
		return {1, {}};
	}
	// Inherited N64_* variables are dropped so they cannot redirect the tools;
	// only n64sym gets N64_INST, naming its own tool directory (see n64_build_rom_from_elf).
	char **env = n64_sanitized_environment();

	i32 result = n64_compile_foreign_sources(&request, files, env);
	if (result == 0) {
		result = n64_build_dsos(request, files, env);
	}
	if (result == 0) {
		result = n64_link_elf(&request, files, env);
	}
	if (result == 0) {
		result = n64_build_rom_from_elf(request, files, env);
	}
	if (result == 0 && rename(alloc_cstring(temporary_allocator(), files.rom_tmp),
	                          alloc_cstring(temporary_allocator(), request.output_filename)) != 0) {
		gb_printf_err("Failed to place N64 ROM at %.*s: %s\n", LIT(request.output_filename), strerror(errno));
		result = 1;
	}
	if (result != 0) {
		gb_printf_err("N64 build failed; intermediates were retained at %.*s\n", LIT(files.dir));
		return {result, files.dir};
	}
	if (request.keep_temp_files) {
		gb_printf_err("Retained N64 build intermediates: %.*s\n", LIT(files.dir));
		return {0, files.dir};
	}
	String sym_bin = n64_path_join(temporary_allocator(), files.sym_sdk, STR_LIT("bin"));
	String generated[] = {files.elf, files.map, files.sym, files.stripped, files.dfs, files.externs, files.msym, files.filled, files.first_map};
	bool clean = true;
	for (String const &path : generated) {
		clean = n64_remove_file_if_present(path) && clean;
	}
	for (auto const &tool : n64_sym_tools) {
		clean = n64_remove_file_if_present(n64_path_join(temporary_allocator(), sym_bin, make_string_c(tool[0]))) && clean;
	}
	for (String const &directory : {sym_bin, files.sym_sdk}) {
		clean = (n64_remove_directory(directory) || errno == ENOENT) && clean;
	}
	clean = n64_remove_tree(files.foreign) && clean;
	clean = n64_remove_tree(files.dso) && clean;
	if (!clean || !n64_remove_directory(files.dir)) {
		gb_printf_err("Warning: could not completely remove N64 build intermediates at %.*s\n", LIT(files.dir));
	}
	return {0, {}};
}
#else
gb_internal String n64_compiler_executable(void) {
	return {};
}

gb_internal N64BuildResult n64_package_rom(N64BuildRequest request) {
	// ponytail: Windows hosts are rejected in n64_prepare_build; this stub only
	// keeps the linker adapter compiling until a Windows packaging path exists.
	gb_printf_err("The integrated N64 ROM build currently requires a POSIX host\n");
	return {1, {}};
}
#endif
