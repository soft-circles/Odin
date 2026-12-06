const rom = ares.args[0];
if (!rom || ares.args.length !== 1)
	throw new Error("usage: overlay.test.js <overlay.z64>");

ares.setHomebrew(true);
ares.setRenderer("none");
ares.loadRom(rom);
ares.resume();
if (!ares.waitLog("ODIN_N64_OVERLAY:", 10))
	throw new Error("the ROM did not report its overlay calls:\n" + ares.log());
const log = ares.log();
if (!log.includes("ODIN_N64_OVERLAY:PASS"))
	throw new Error("the Odin overlay failed:\n" + log);
console.log("overlay: an Odin package -n64-dso module loads and runs through the test's DSO loader PASS");
