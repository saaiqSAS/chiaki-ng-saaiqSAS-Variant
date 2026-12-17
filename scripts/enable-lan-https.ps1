# SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
# Run with PowerShell 7 on the Chiaki host. The CA private key is never saved.
param(
    [Parameter(Mandatory = $true)][string]$Address,
    [string]$OutputDirectory = $PSScriptRoot,
    [switch]$Force
)
$ErrorActionPreference = 'Stop'
if ($PSVersionTable.PSVersion -lt [version]'7.2') { throw 'PowerShell 7.2 or newer is required.' }
$ip = [System.Net.IPAddress]::Parse($Address)
if ($ip.AddressFamily -ne [System.Net.Sockets.AddressFamily]::InterNetwork) { throw 'Enter the host IPv4 address shown in Chiaki.' }
$OutputDirectory = [System.IO.Path]::GetFullPath($OutputDirectory)
if (-not [System.IO.Directory]::Exists($OutputDirectory)) { throw 'The output directory does not exist.' }
$certPath = Join-Path $OutputDirectory 'lan-share-cert.pem'
$keyPath = Join-Path $OutputDirectory 'lan-share-key.pem'
$rootPath = Join-Path $OutputDirectory 'lan-share-root.cer'
if (-not $Force -and (@($certPath,$keyPath,$rootPath) | Where-Object { Test-Path -LiteralPath $_ })) {
    throw 'Certificate files already exist. Use -Force to replace them and trust the new root on clients.'
}
$rsaRoot = [System.Security.Cryptography.RSA]::Create(2048)
$rsaLeaf = [System.Security.Cryptography.RSA]::Create(2048)
$root = $leaf = $null
try {
    $hash = [System.Security.Cryptography.HashAlgorithmName]::SHA256
    $padding = [System.Security.Cryptography.RSASignaturePadding]::Pkcs1
    $rootRequest = [System.Security.Cryptography.X509Certificates.CertificateRequest]::new('CN=Chiaki LAN local CA', $rsaRoot, $hash, $padding)
    $rootRequest.CertificateExtensions.Add([System.Security.Cryptography.X509Certificates.X509BasicConstraintsExtension]::new($true,$true,0,$true))
    $rootRequest.CertificateExtensions.Add([System.Security.Cryptography.X509Certificates.X509KeyUsageExtension]::new([System.Security.Cryptography.X509Certificates.X509KeyUsageFlags]::KeyCertSign -bor [System.Security.Cryptography.X509Certificates.X509KeyUsageFlags]::CrlSign,$true))
    $rootId = [System.Security.Cryptography.X509Certificates.X509SubjectKeyIdentifierExtension]::new($rootRequest.PublicKey,$false)
    $rootRequest.CertificateExtensions.Add($rootId)
    $now = [DateTimeOffset]::UtcNow
    $root = $rootRequest.CreateSelfSigned($now.AddMinutes(-5),$now.AddYears(3))
    $leafRequest = [System.Security.Cryptography.X509Certificates.CertificateRequest]::new('CN=Chiaki LAN', $rsaLeaf, $hash, $padding)
    $leafRequest.CertificateExtensions.Add([System.Security.Cryptography.X509Certificates.X509BasicConstraintsExtension]::new($false,$false,0,$true))
    $leafRequest.CertificateExtensions.Add([System.Security.Cryptography.X509Certificates.X509KeyUsageExtension]::new([System.Security.Cryptography.X509Certificates.X509KeyUsageFlags]::DigitalSignature -bor [System.Security.Cryptography.X509Certificates.X509KeyUsageFlags]::KeyEncipherment,$true))
    $eku = [System.Security.Cryptography.OidCollection]::new()
    $null = $eku.Add([System.Security.Cryptography.Oid]::new('1.3.6.1.5.5.7.3.1'))
    $leafRequest.CertificateExtensions.Add([System.Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension]::new($eku,$false))
    $san = [System.Security.Cryptography.X509Certificates.SubjectAlternativeNameBuilder]::new()
    $san.AddIpAddress($ip); $san.AddDnsName('localhost')
    $leafRequest.CertificateExtensions.Add($san.Build())
    $leafRequest.CertificateExtensions.Add([System.Security.Cryptography.X509Certificates.X509SubjectKeyIdentifierExtension]::new($leafRequest.PublicKey,$false))
    # DER AuthorityKeyIdentifier containing the CA's 20-byte subject key identifier.
    [byte[]]$authorityId = @(0x30,0x16,0x80,0x14) + [Convert]::FromHexString($rootId.SubjectKeyIdentifier)
    $leafRequest.CertificateExtensions.Add([System.Security.Cryptography.X509Certificates.X509Extension]::new('2.5.29.35',$authorityId,$false))
    $serial = [byte[]]::new(16)
    [System.Security.Cryptography.RandomNumberGenerator]::Fill($serial)
    $serial[0] = ($serial[0] -band 0x7f) -bor 1
    $leaf = $leafRequest.Create($root,$now.AddMinutes(-5),$now.AddYears(1),$serial)
    $utf8 = [System.Text.UTF8Encoding]::new($false)
    [System.IO.File]::WriteAllText($keyPath,$rsaLeaf.ExportPkcs8PrivateKeyPem(),$utf8)
    [System.IO.File]::WriteAllText($certPath,$leaf.ExportCertificatePem(),$utf8)
    [System.IO.File]::WriteAllBytes($rootPath,$root.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Cert))
    if ($IsWindows) {
        try {
            $acl = Get-Acl -LiteralPath $keyPath
            $acl.SetAccessRuleProtection($true,$false)
            $sid = [System.Security.Principal.WindowsIdentity]::GetCurrent().User
            $rule = [System.Security.AccessControl.FileSystemAccessRule]::new($sid,'FullControl','Allow')
            $acl.AddAccessRule($rule)
            Set-Acl -LiteralPath $keyPath -AclObject $acl
        } catch { Write-Warning 'Could not restrict the key file permissions. Keep the key private.' }
    }
    $fingerprint = [Convert]::ToHexString([System.Security.Cryptography.SHA256]::HashData($root.RawData))
    Write-Host "Restart Chiaki and open https://${Address}:8443"
    Write-Host "Trust lan-share-root.cer on each client. SHA-256: $fingerprint"
    Write-Host 'Keep lan-share-key.pem private. Never copy it to clients.'
} finally {
    if ($leaf) { $leaf.Dispose() }
    if ($root) { $root.Dispose() }
    $rsaLeaf.Dispose(); $rsaRoot.Dispose()
}
