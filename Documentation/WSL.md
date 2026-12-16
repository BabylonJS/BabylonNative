# Building on Windows, Targeting Linux via WSL

WSL is the Windows Subsystem for Linux, which allows you to run Linux applications
inside Windows. It is available in recent builds of Windows 10 (>19041) and in
Windows 11. Babylon Native development requires WSL2; WSL1 is not supported.

The reproducible WSL configuration is Ubuntu 24.04 x86_64 with JavaScriptCore 4.1
and OpenGL. Other distributions are not tested. Follow
[these instructions](https://learn.microsoft.com/windows/wsl/tutorials/gui-apps)
only if you want to run the Playground interactively through WSLg; the documented
test commands use Xvfb and do not require a visible desktop.

Clone into the Linux filesystem (for example, under `~`) rather than building under
`/mnt/c`; dependency-heavy builds are substantially slower on a mounted Windows
filesystem.

Install Linux Node.js and npm at the versions listed in
[Building](../BUILDING.md#all-development-platforms). Windows executables are commonly
appended to the WSL `PATH`, so verify that both commands resolve inside Linux:

```bash
command -v node
command -v npm
```

Neither command should resolve to a Windows Node.js installation. A shell wrapper
under `/mnt/` is valid when it invokes Linux `node` and `npm`, but Windows
`npm.cmd` cannot build Linux test assets. Then follow
[Building on Ubuntu, Targeting Linux](../BUILDING.md#building-on-ubuntu-targeting-linux)
without changing its paths or commands.

After building, the interactive Playground is
`build/Linux/Apps/Playground/Playground`. You should see a Playground window appear,
and output will be displayed in your shell.
![image](https://user-images.githubusercontent.com/1342157/139491825-1ae992a3-d641-4ed6-b7df-f5126dc0d2e5.png)
