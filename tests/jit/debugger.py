"""A stand-in for StikDebug, run inside lldb on a Mac: answers the breakpoints of w64/jit_mem.c as its universal.js does."""
import lldb


def __lldb_init_module(debugger, _):
    debugger.SetAsync(False)
    target = debugger.GetSelectedTarget()
    process = target.Launch(lldb.SBLaunchInfo([]), lldb.SBError())
    while process.GetState() == lldb.eStateStopped:
        frame = process.GetSelectedThread().GetFrameAtIndex(0)
        x = {n: frame.FindRegister(n) for n in ("x0", "x1", "x16")}
        if process.ReadMemory(frame.GetPC(), 4, lldb.SBError()) != (0xD4200000 | 0xF00D << 5).to_bytes(4, "little"):
            print("stopped somewhere else:", frame)
            process.Kill()
            return
        command, address, size = (x[n].GetValueAsUnsigned() for n in ("x16", "x0", "x1"))
        print(f"debugger: command {command}, {size >> 10} KB")
        if command == 1 and not address:
            x["x0"].SetValueFromCString(str(process.AllocateMemory(size, lldb.ePermissionsReadable | lldb.ePermissionsExecutable, lldb.SBError())))
        frame.SetPC(frame.GetPC() + 4)
        if command == 0:
            process.Detach()
            return
        process.Continue()
