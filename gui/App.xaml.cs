using System.Windows;

namespace WeChat_PC_x_GUI;

public partial class App : System.Windows.Application
{
    protected override async void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);
        var window = new MainWindow();
        MainWindow = window;

        // StartupUri would show the panel before Loaded can hide it.
        if (!StartInTray(e.Args)) window.RestoreWindow();
        await window.StartPollingAsync();
    }

    private static bool StartInTray(string[] args) =>
        args.Contains("--minimized", StringComparer.OrdinalIgnoreCase);
}
