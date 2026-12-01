const rom = ares.args[0];
if (!rom || ares.args.length !== 1)
	throw new Error("usage: rom.test.js <math_acos.z64>");

ares.setHomebrew(true);
ares.setRenderer("none");
ares.loadRom(rom);
ares.resume();
if (!ares.waitLog("ODIN_N64_MATH_ACOS_DONE", 10))
	throw new Error("core:math acos/asin probe did not finish (a floating-point exception stops it):\n" + ares.log());
const log = ares.log();
if (log.includes("ODIN_N64_MATH_ACOS_FAIL:") || !log.includes("ODIN_N64_MATH_ACOS_PASS"))
	throw new Error("core:math acos/asin failure:\n" + log);
console.log("math_acos: core:math acos and asin match reference values on a big-endian target PASS");
