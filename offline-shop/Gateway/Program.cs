using NageOfflineShop.Gateway;

var config=Array.IndexOf(args,"--config");
string path=config>=0&&config+1<args.Length?args[config+1]:Path.Combine(AppContext.BaseDirectory,"settings.json");
var settings=GatewaySettings.Load(path);
await using var app=GatewayApplication.Build(settings);
await app.RunAsync();
