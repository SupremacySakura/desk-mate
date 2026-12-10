[LangOptions]
LanguageName=简体中文
LanguageID=$0804
LanguageCodePage=936

[Messages]
SetupAppTitle=安装 桌伴副屏
SetupWindowTitle=安装 — %1
UninstallAppTitle=卸载 桌伴副屏
UninstallAppFullTitle=%1 卸载程序

InformationTitle=提示
ConfirmTitle=确认
ErrorTitle=错误

ButtonBack=< 上一步(&B)
ButtonNext=下一步(&N) >
ButtonInstall=安装(&I)
ButtonOK=确定
ButtonCancel=取消
ButtonYes=是(&Y)
ButtonYesToAll=全是(&A)
ButtonNo=否(&N)
ButtonNoToAll=全否(&O)
ButtonFinish=完成(&F)
ButtonBrowse=浏览(&R)...
ButtonWizardBrowse=浏览(&R)...
ButtonNewFolder=新建文件夹(&M)

WelcomeLabel1=欢迎使用 [name] 安装向导
WelcomeLabel2=本向导将在您的电脑上安装 [name/ver]。%n%n安装过程中将按需配置 Parsec 虚拟显示器驱动，以便直接将手机/平板连接为独立扩展副屏。%n%n建议在继续前关闭其他正在运行的应用程序。
ClickNext=点击「下一步」继续，或点击「取消」退出安装。

WizardSelectDir=选择目标位置
SelectDirDesc=您想将 [name] 安装到何处？
SelectDirLabel3=安装程序将把 [name] 安装到以下文件夹中。
SelectDirBrowseLabel=若要继续，请点击「下一步」。若要选择其他文件夹，请点击「浏览」。
DiskSpaceMBLabel=至少需要 [mb] MB 的可用磁盘空间。
DirExistsTitle=文件夹已存在
DirExists=文件夹：%n%n%1%n%n已经存在。是否仍要安装到此文件夹（将覆盖升级现有程序并保留您的个人配置）？
DirDoesntExistTitle=文件夹不存在
DirDoesntExist=文件夹：%n%n%1%n%n不存在。是否要创建该文件夹？

WizardSelectTasks=选择附加任务
SelectTasksDesc=您希望执行哪些附加任务？
SelectTasksLabel2=请选择在安装 [name] 时要执行的附加任务，然后点击「下一步」。

WizardReady=准备安装
ReadyLabel1=安装程序现已准备好在您的电脑上安装 [name]。
ReadyLabel2a=点击「安装」继续，或点击「上一步」查看或更改设置。
ReadyLabel2b=点击「安装」继续。
ReadyMemoDir=目标位置：
ReadyMemoTasks=附加任务：

WizardPreparing=正在准备安装
PreparingDesc=安装程序正在准备将 [name] 安装到您的电脑中。
ApplicationsFound=以下应用程序正在使用需要由安装程序更新的文件。建议允许安装程序自动关闭这些应用程序。
ApplicationsFound2=以下应用程序正在使用需要由安装程序更新的文件。建议允许安装程序自动关闭这些应用程序。安装完成后，安装程序将尝试重新启动这些应用程序。
CloseApplications=自动关闭应用程序(&A)
DontCloseApplications=不关闭应用程序(&D)
ErrorCloseApplications=安装程序无法自动关闭所有应用程序。建议在继续前手动关闭所有使用待更新文件的程序。

WizardInstalling=正在安装
InstallingLabel=安装程序正在将 [name] 安装到您的电脑中，请稍候。
StatusExtractFiles=正在释放程序与驱动文件...
StatusCreateIcons=正在创建快捷方式...
StatusCreateRegistryEntries=正在写入注册表项...
StatusRunProgram=正在完成安装后配置...
StatusRollback=正在回滚更改...

FinishedHeadingLabel=[name] 安装完成
FinishedLabelNoIcons=安装程序已在您的电脑上完成 [name] 的安装。
FinishedLabel=安装程序已在您的电脑上完成 [name] 的安装。您可以通过已创建的快捷方式运行该应用程序。
ClickFinish=点击「完成」退出安装向导。

ConfirmUninstall=您确定要完全卸载 %1 及其组件吗？
UninstallStatusLabel=正在从您的电脑中移除 %1，请稍候...
UninstalledAll=%1 已成功从您的电脑中移除。
UninstalledMost=%1 卸载完成。%n%n部分文件无法自动移除，您可在需要时手动删除。
UninstalledAndNeedsRestart=若要完成 %1 的卸载，必须重新启动您的电脑。%n%n是否立即重启？
OnlyAdminCanUninstall=此卸载程序只能由具有管理员权限的用户运行。

[CustomMessages]
LaunchProgram=立即启动 %1
TaskGroupDrivers=虚拟显示器驱动（扩展副屏必需）：
TaskGroupShortcuts=快捷方式：
TaskGroupStartup=启动选项：
TaskInstallParsecVdd=安装 Parsec Virtual Display 虚拟屏驱动（推荐）
ParsecAlreadyInstalledTag=已安装，将自动跳过
TaskDesktopIcon=创建桌面快捷方式
TaskStartMenuIcon=创建开始菜单快捷方式
TaskAutoStart=开机自动启动桌伴副屏
InstallingParsecVdd=正在静默安装 Parsec Virtual Display 虚拟屏驱动，请稍候...
ParsecInstallFailedWarning=Parsec Virtual Display 驱动未能自动静默安装或未立即就绪（退出码：%1）。%n%n桌伴副屏主程序已成功安装。您稍后可在桌伴副屏「设置 → 环境与驱动」点击「安装驱动」，或手动运行安装目录下的 drivers\parsec-vdd-0.45.0.0-setup.exe。
CloseRunningAppPrompt=检测到「桌伴副屏」正在运行，需要关闭后才能继续。请点击「确定」尝试自动关闭并继续。
UninstallParsecTitle=卸载附加驱动选项
UninstallParsecHeader=检测到系统中已安装 Parsec Virtual Display 虚拟屏驱动。
UninstallParsecDesc=默认情况下将保留该驱动（避免影响 Parsec 等其他需要虚拟显示器的软件）。如果您不再需要它，可勾选下方选项一并卸载：
UninstallParsecCheckbox=同时卸载 Parsec 虚拟屏驱动
UninstallContinueBtn=继续卸载
UninstallKeepOnlyBtn=仅卸载主程序
UninstallingParsecVdd=正在卸载 Parsec 虚拟屏驱动...
