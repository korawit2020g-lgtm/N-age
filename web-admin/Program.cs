using NageWeb;
var app = await Bootstrap.Create(args);
if (app is null) return;
WebApi.Map(app);
await app.Services.GetRequiredService<Db>().Check();
await ShutdownGuard.RunAsync(app);
