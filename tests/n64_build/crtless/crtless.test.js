const rom = ares.args[0];
if (!rom || ares.args.length !== 1)
	throw new Error("usage: crtless.test.js <crtless.z64>");

ares.setHomebrew(true);
ares.setRenderer("none");
ares.loadRom(rom);
ares.resume();
if (!ares.waitLog("ODIN_N64_CRTLESS:PANIC", 10))
	throw new Error("the panic did not reach the write hook:\n" + ares.log());
const log = ares.log();
const pass = log.indexOf("ODIN_N64_CRTLESS:HEAP_MEMCMP_WRITE:PASS");
if (log.includes("ODIN_N64_CRTLESS:FAIL") || pass < 0 || pass > log.indexOf("ODIN_N64_CRTLESS:PANIC"))
	throw new Error("crt-less checks failed:\n" + log);
console.log("crtless: heap, memcmp, mem* (the runtime's or the app's), write and abort hooks with no crt or libc PASS");
