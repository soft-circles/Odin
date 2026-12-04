const rom = ares.args[0];
if (!rom || ares.args.length !== 1)
	throw new Error("usage: rom.test.js <by_value_params.z64>");

ares.setHomebrew(true);
ares.setRenderer("none");
ares.loadRom(rom);
ares.resume();
if (!ares.waitLog("ODIN_N64_BY_VALUE_DONE", 10))
	throw new Error("by-value parameter probe did not finish:\n" + ares.log());
const log = ares.log();
if (log.includes("ODIN_N64_BY_VALUE_FAIL:") || !log.includes("ODIN_N64_BY_VALUE_PASS"))
	throw new Error("by-value parameter failure:\n" + log);
console.log("by_value_params: parameters keep their value at the call and operands are read left to right PASS");
