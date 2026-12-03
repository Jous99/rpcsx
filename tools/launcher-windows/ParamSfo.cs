using System.IO;
using System.Text;

namespace RpcsxLauncher;

// Reads sce_sys/param.sfo, the key/value table that names a PS4 application.
static class ParamSfo
{
    const uint kMagic = 0x46535000; // "\0PSF"
    const ushort kFormatInt32 = 0x0404;

    public static Dictionary<string, object> Read(string path)
    {
        var result = new Dictionary<string, object>(StringComparer.Ordinal);
        byte[] data;
        try
        {
            data = File.ReadAllBytes(path);
        }
        catch (IOException)
        {
            return result;
        }
        catch (UnauthorizedAccessException)
        {
            return result;
        }

        if (data.Length < 20 || BitConverter.ToUInt32(data, 0) != kMagic)
        {
            return result;
        }

        var keyTable = BitConverter.ToUInt32(data, 8);
        var dataTable = BitConverter.ToUInt32(data, 12);
        var count = BitConverter.ToUInt32(data, 16);

        for (var i = 0u; i < count; ++i)
        {
            var entry = 20 + (long)i * 16;
            if (entry + 16 > data.Length)
            {
                break;
            }

            var keyOffset = keyTable + BitConverter.ToUInt16(data, (int)entry);
            var format = BitConverter.ToUInt16(data, (int)entry + 2);
            var length = BitConverter.ToUInt32(data, (int)entry + 4);
            var valueOffset = dataTable + BitConverter.ToUInt32(data, (int)entry + 12);

            if (keyOffset >= data.Length || valueOffset + length > data.Length)
            {
                continue;
            }

            var keyEnd = Array.IndexOf(data, (byte)0, (int)keyOffset);
            if (keyEnd < 0)
            {
                continue;
            }

            var key = Encoding.ASCII.GetString(data, (int)keyOffset, keyEnd - (int)keyOffset);
            if (format == kFormatInt32 && length >= 4)
            {
                result[key] = BitConverter.ToUInt32(data, (int)valueOffset);
            }
            else
            {
                result[key] = Encoding.UTF8.GetString(data, (int)valueOffset, (int)length).TrimEnd('\0');
            }
        }

        return result;
    }
}
