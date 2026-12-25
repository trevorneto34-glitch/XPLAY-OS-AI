using Windows.ApplicationModel.Activation;
using Windows.UI.Xaml;
namespace XPLAY.Frontend
{
    sealed partial class App : Application
    {
        public App() { InitializeComponent(); }
        protected override void OnLaunched(LaunchActivatedEventArgs e)
        {
            var root = Window.Current.Content as MainPage;
            if (root == null) { root = new MainPage(); Window.Current.Content = root; }
            Window.Current.Activate();
        }
    }
}