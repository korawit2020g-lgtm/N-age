using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace NageOfflineCompanion;

internal sealed record RetainedSession(string Endpoint, string Token, DateTimeOffset SavedUtc, string? CertificateSha256 = null);

internal interface ITokenVault
{
    RetainedSession? Load(CompanionConfig config);
    void Save(CompanionConfig config, string token);
    void Clear();
}

internal sealed class DpapiTokenVault : ITokenVault
{
    private readonly string path;
    private static readonly byte[] Entropy = Encoding.UTF8.GetBytes("Nage9.OfflineShop.TokenVault.v1");
    internal DpapiTokenVault(string? file = null) => path = file ?? Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "Nage9", "OfflineShop", "retained-session.dpapi");

    private static string Endpoint(CompanionConfig config) => config.GatewayUri().GetLeftPart(UriPartial.Authority);
    internal static bool ValidToken(string? token) => token is not null && Regex.IsMatch(token, "\\A[A-Za-z0-9_-]{43}\\z");

    private static bool IsReparsePoint(string targetPath)
    {
        try { return (File.GetAttributes(targetPath) & FileAttributes.ReparsePoint) != 0; }
        catch (Exception ex) when (ex is FileNotFoundException or DirectoryNotFoundException) { return false; }
    }

    private static void RejectReparsePoints(string filePath)
    {
        string fullPath = Path.GetFullPath(filePath);
        string? directory = Path.GetDirectoryName(fullPath);
        if (!string.IsNullOrEmpty(directory) && IsReparsePoint(directory))
            throw new CompanionException("โฟลเดอร์เก็บข้อมูลร้านไม่ปลอดภัย กรุณาใช้โฟลเดอร์ปกติที่ไม่ใช่ symlink/junction");
        if (IsReparsePoint(fullPath))
            throw new CompanionException("ไฟล์เก็บข้อมูลร้านไม่ปลอดภัย กรุณาใช้ไฟล์ปกติที่ไม่ใช่ symlink/junction");
    }

    public RetainedSession? Load(CompanionConfig config)
    {
        string endpoint = Endpoint(config);
        try
        {
            RejectReparsePoints(path);
            if (!File.Exists(path)) return null;
            using var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
            if (file.Length > 16 * 1024) throw new CompanionException("ข้อมูลร้านเดิมมีขนาดผิดปกติ");
            byte[] cipher = new byte[checked((int)file.Length)];
            file.ReadExactly(cipher);
            byte[] plain = ProtectedData.Unprotect(cipher, Entropy, DataProtectionScope.CurrentUser);
            try
            {
                var saved = JsonSerializer.Deserialize<RetainedSession>(plain,
                    new JsonSerializerOptions { MaxDepth = 8 });
                if (saved is null || !ValidToken(saved.Token))
                    throw new CompanionException("ข้อมูลร้านเดิมไม่ถูกต้อง");
                if (!string.Equals(saved.Endpoint, endpoint, StringComparison.OrdinalIgnoreCase))
                    throw new CompanionException("มีข้อมูลร้านเดิมของ Server อื่นอยู่ กรุณาใช้ไฟล์ตั้งค่า Server เดิมก่อนปิดร้าน");
                // Bind retained tokens to the pinned server certificate SHA-256 as well as the endpoint.
                // Legacy files without CertificateSha256 (null) match only an unpinned config ("").
                string savedPin = saved.CertificateSha256 ?? "";
                if (!string.Equals(savedPin, config.CertificateSha256, StringComparison.OrdinalIgnoreCase))
                    throw new CompanionException("ใบรับรองของ Server ไม่ตรงกับข้อมูลร้านเดิม กรุณาใช้ไฟล์ตั้งค่าชุดเดิมก่อนปิดร้าน");
                return saved;
            }
            finally { CryptographicOperations.ZeroMemory(plain); }
        }
        catch (CompanionException) { throw; }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or CryptographicException or JsonException)
        { throw new CompanionException("อ่านข้อมูลร้านเดิมของบัญชี Windows นี้ไม่ได้ กรุณาติดต่อผู้ดูแล อย่าลบข้อมูลร้านเดิมเอง"); }
    }

    public void Save(CompanionConfig config, string token)
    {
        if (!ValidToken(token)) throw new CompanionException("ไม่ได้รับสิทธิ์ควบคุมร้านจาก Server จึงยังเก็บข้อมูลร้านไม่ได้");
        byte[] plain = JsonSerializer.SerializeToUtf8Bytes(
            new RetainedSession(Endpoint(config), token, DateTimeOffset.UtcNow, config.CertificateSha256));
        try
        {
            RejectReparsePoints(path);
            byte[] cipher = ProtectedData.Protect(plain, Entropy, DataProtectionScope.CurrentUser);
            string fullPath = Path.GetFullPath(path);
            string directory = Path.GetDirectoryName(fullPath)!;
            Directory.CreateDirectory(directory);
            RejectReparsePoints(fullPath);
            string temporary = Path.Combine(directory, $".session-{Guid.NewGuid():N}.tmp");
            try
            {
                using (var file = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                { file.Write(cipher); file.Flush(flushToDisk: true); }
                RejectReparsePoints(fullPath);
                File.Move(temporary, fullPath, overwrite: true);
            }
            finally { if (File.Exists(temporary)) File.Delete(temporary); }
        }
        catch (CompanionException) { throw; }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or CryptographicException)
        { throw new CompanionException("เก็บสิทธิ์ควบคุมร้านในเครื่องนี้ไม่ได้ จึงยังส่งคำขอฝากร้านไม่ได้ กรุณาตรวจสิทธิ์เขียนโฟลเดอร์ผู้ใช้"); }
        finally { CryptographicOperations.ZeroMemory(plain); }
    }

    public void Clear()
    {
        try
        {
            RejectReparsePoints(path);
            if (File.Exists(path)) File.Delete(path);
        }
        catch (CompanionException) { throw; }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        { throw new CompanionException("ล้างข้อมูลร้านที่ปิดแล้วไม่ได้ กรุณาปิดและเปิดตัวช่วยใหม่เพื่อตรวจสถานะอีกครั้ง"); }
    }
}
