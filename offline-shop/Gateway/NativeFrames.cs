using System.Buffers.Binary;

namespace NageOfflineShop.Gateway;

// Read-only recognition of server frames. It never changes forwarded bytes.
public sealed class NativeFrames(int maximumPayload)
{
    readonly byte[] header=new byte[2],payload=new byte[maximumPayload];
    int headerCount,payloadCount,expected;
    public long Count {get;private set;}
    public ushort? LastOpcode {get;private set;}
    public List<bool> Feed(ReadOnlySpan<byte> input)
    {
        var changes=new List<bool>();
        while(!input.IsEmpty)
        {
            if(headerCount<2)
            {
                int n=Math.Min(2-headerCount,input.Length);input[..n].CopyTo(header.AsSpan(headerCount));headerCount+=n;input=input[n..];
                if(headerCount<2)continue;
                expected=BinaryPrimitives.ReadUInt16LittleEndian(header);
                if(expected>payload.Length)throw new InvalidDataException("Native server frame bound exceeded.");
            }
            int take=Math.Min(expected-payloadCount,input.Length);input[..take].CopyTo(payload.AsSpan(payloadCount));payloadCount+=take;input=input[take..];
            if(payloadCount!=expected)continue;
            Count++;
            // INetwork permits zero/one-byte payloads. They have no opcode to
            // inspect, but remain valid raw tunnel bytes.
            if(expected>=2)
            {
                ushort opcode=BinaryPrimitives.ReadUInt16LittleEndian(payload);
                LastOpcode=opcode;
                if(expected==2&&opcode==0x2a7e)changes.Add(true);
                else if(expected==2&&opcode==0x2a82)changes.Add(false);
            }
            headerCount=payloadCount=expected=0;
        }
        return changes;
    }
}
