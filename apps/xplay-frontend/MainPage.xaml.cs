using System;
using System.Collections.ObjectModel;
using System.Linq;
using Windows.Storage.Pickers;
using Windows.System;
using Windows.UI.Xaml;
using Windows.UI.Xaml.Controls;
using Newtonsoft.Json;
namespace XPLAY.Frontend
{
    public sealed partial class MainPage : Page
    {
        private readonly ObservableCollection<GameEntry> _games = new ObservableCollection<GameEntry>();
        public MainPage() { InitializeComponent(); GamesList.ItemsSource = _games; }
        private void Home_Click(object sender, RoutedEventArgs e) { PageTitle.Text = "Sua biblioteca, em um só lugar."; StatusText.Text = "Escolha um jogo e envie a solicitação ao XPLAY Executor."; }
        private void Library_Click(object sender, RoutedEventArgs e) { PageTitle.Text = "Biblioteca"; StatusText.Text = _games.Count + " jogo(s) importado(s)."; }
        private void Settings_Click(object sender, RoutedEventArgs e) { PageTitle.Text = "Configurações"; StatusText.Text = "Frontend e Executor são pacotes separados. A comunicação usa o protocolo xplayexec."; }
        private async void ImportJson_Click(object sender, RoutedEventArgs e)
        {
            var picker = new FileOpenPicker(); picker.SuggestedStartLocation = PickerLocationId.DocumentsLibrary; picker.FileTypeFilter.Add(".json");
            var file = await picker.PickSingleFileAsync(); if (file == null) return;
            try {
                var json = await Windows.Storage.FileIO.ReadTextAsync(file);
                var catalog = JsonConvert.DeserializeObject<GameCatalog>(json);
                if (catalog == null || catalog.Games == null) throw new Exception("O JSON não contém a lista games.");
                foreach (var game in catalog.Games.Where(g => !String.IsNullOrWhiteSpace(g.Name) && !String.IsNullOrWhiteSpace(g.Executable))) _games.Add(game);
                StatusText.Text = "Catálogo lido. Jogos válidos: " + _games.Count + ".";
            } catch (Exception ex) { StatusText.Text = "JSON inválido: " + ex.Message; }
        }
        private async void Play_Click(object sender, RoutedEventArgs e)
        {
            var button = sender as Button; var name = button == null ? null : button.Tag as string; if (String.IsNullOrWhiteSpace(name)) return;
            var uri = new Uri("xplayexec://launch?game=" + Uri.EscapeDataString(name));
            var launched = await Launcher.LaunchUriAsync(uri);
            StatusText.Text = launched ? "Solicitação enviada ao Executor: " + name : "Executor não instalado ou protocolo ainda não registrado.";
        }
    }
    public sealed class GameCatalog { public System.Collections.Generic.List<GameEntry> Games { get; set; } }
    public sealed class GameEntry { public string Name { get; set; } public string Executable { get; set; } public string Architecture { get; set; } public string Runtime { get; set; } }
}