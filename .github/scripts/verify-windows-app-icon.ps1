param(
    [Parameter(Mandatory = $true)][string]$Executable,
    [Parameter(Mandatory = $true)][string]$Icon
)
$ErrorActionPreference = 'Stop'

# Open the executable as data, without running its code. Compare each Windows
# icon resource frame with the source ICO, independent of DPI or shell caches.
Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.Runtime.InteropServices;

public static class InvokeIconResource {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr LoadLibraryEx(string path, IntPtr file, uint flags);
    [DllImport("kernel32.dll")]
    private static extern bool FreeLibrary(IntPtr module);
    [DllImport("kernel32.dll", EntryPoint = "FindResourceW", ExactSpelling = true, CharSet = CharSet.Unicode)]
    private static extern IntPtr FindNamedResource(IntPtr module, string name, IntPtr type);
    [DllImport("kernel32.dll", EntryPoint = "FindResourceW", ExactSpelling = true)]
    private static extern IntPtr FindNumberedResource(IntPtr module, IntPtr name, IntPtr type);
    [DllImport("kernel32.dll")]
    private static extern int SizeofResource(IntPtr module, IntPtr resource);
    [DllImport("kernel32.dll")]
    private static extern IntPtr LoadResource(IntPtr module, IntPtr resource);
    [DllImport("kernel32.dll")]
    private static extern IntPtr LockResource(IntPtr resource);

    private static byte[] ReadResource(IntPtr module, IntPtr resource) {
        if (resource == IntPtr.Zero) throw new InvalidDataException("Missing Windows icon resource.");
        int size = SizeofResource(module, resource);
        IntPtr data = LockResource(LoadResource(module, resource));
        if (size <= 0 || data == IntPtr.Zero) throw new InvalidDataException("Empty Windows icon resource.");
        byte[] bytes = new byte[size];
        Marshal.Copy(data, bytes, 0, size);
        return bytes;
    }

    public static void Check(string executable, string icon) {
        const uint loadLibraryAsDatafile = 2;
        const int rtGroupIcon = 14, rtIcon = 3;
        byte[] source = File.ReadAllBytes(icon);
        IntPtr module = LoadLibraryEx(executable, IntPtr.Zero, loadLibraryAsDatafile);
        if (module == IntPtr.Zero) throw new InvalidDataException("Could not open executable resources.");
        try {
            byte[] group = ReadResource(module, FindNamedResource(module, "IDI_INVOICE", new IntPtr(rtGroupIcon)));
            int count = BitConverter.ToUInt16(source, 4);
            if (count == 0 || group.Length != 6 + 14 * count || BitConverter.ToUInt16(group, 4) != count)
                throw new InvalidDataException("Embedded icon frame count differs from source ICO.");
            for (int frame = 0; frame < count; frame++) {
                int expectedEntry = 6 + 16 * frame;
                int embeddedEntry = 6 + 14 * frame;
                if (group[embeddedEntry] != source[expectedEntry] ||
                    group[embeddedEntry + 1] != source[expectedEntry + 1])
                    throw new InvalidDataException("Embedded icon frame dimensions differ from source ICO.");
                int id = BitConverter.ToUInt16(group, embeddedEntry + 12);
                int expectedLength = BitConverter.ToInt32(source, expectedEntry + 8);
                int expectedOffset = BitConverter.ToInt32(source, expectedEntry + 12);
                byte[] bytes = ReadResource(module, FindNumberedResource(module, new IntPtr(id), new IntPtr(rtIcon)));
                if (bytes.Length != expectedLength)
                    throw new InvalidDataException("Embedded icon frame length differs from source ICO.");
                for (int offset = 0; offset < bytes.Length; offset++)
                    if (bytes[offset] != source[expectedOffset + offset])
                        throw new InvalidDataException("Embedded icon frame differs from source ICO.");
            }
        } finally { FreeLibrary(module); }
    }
}
'@
[InvokeIconResource]::Check((Resolve-Path -LiteralPath $Executable).Path, (Resolve-Path -LiteralPath $Icon).Path)
