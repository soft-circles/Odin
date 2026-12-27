// A DSO module -n64-dso builds into the -n64-assets directory: name is its path there, ending in .dso. Its sources are
// C, C++ and VR4300 assembly files, or package, one Odin package directory, which a second run of this compiler builds
// into objects.
struct N64Dso {
	String name;
	Array<String> sources;
	String package;
};

// N64 ROM settings parsed from the command line. Shared by BuildContext and
// the n64_build.cpp packaging module so the adapter in linker.cpp does not
// copy them field by field.
struct N64BuildSettings {
	String sdk_root;
	String sdk_description; // the SDK description file; see n64_load_sdk_description
	String title;
	String region;
	String save_type;
	String controllers[4];
	String assets;
	String metadata;
	String pack; // runs `<pack> --n64-tool <tool> ...` in place of the SDK's packaging tools
	String cflags; // appended to the SDK flags for foreign .c, .cpp and .S sources
	Array<N64Dso> dsos;
	Array<String> dso_odin_flags; // this command line's flags an Odin package module is built with; see n64_build_dsos
	String compiler;              // this compiler's executable, which builds Odin package modules
	bool   rtc;
	bool   place;                 // -n64-place: the pack writes the script of a second link from the first one's map
	bool   no_small_data;         // -n64-no-small-data: no .sdata or .sbss and no $gp-relative access, as in a DSO
};
