# Isolated offline-shop transport soak

Run from the workspace:

```powershell
dotnet run --project offline-shop/SoakTests/SoakTests.csproj -c Release -- C:\Users\admin\Documents\ChatGPT\N-age
```

The test uses the actual Companion bridge and Gateway with a synthetic TCP backend on loopback. Port 17001 must be free before launch. It keeps a detached seller session for at least 130 real seconds, closes the mock seller game socket, reconnects a separate buyer twice, drains synthetic protocol-shaped frames and explicitly closes both upstream sessions.

Results are written to `.staging/offline-soak-qa/report.json`. Bearer tokens are never written to that report.

This does **not** run the native game, test the native Map timeout patch, access SQL, create player accounts, verify an in-game shop's visibility, execute a real sale or change the remote Server. The synthetic backend deliberately has no native game rules or timeout policy.
