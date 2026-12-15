SET NOCOUNT ON;
IF EXISTS(SELECT 1 FROM dbo.NpcDrop WHERE (itemid=1001 AND prob<>2000000) OR(itemid=1002 AND prob<>4000000)
 OR(itemid=45001 AND(prob<>3000000 OR minMoney<>100 OR maxMoney<>200 OR gop<>37))
 OR(itemid=45002 AND(prob<>1000000 OR minMoney<>300 OR maxMoney<>700 OR gop<>99)))
 RAISERROR('fixture policy mismatch',16,1);
SELECT CONVERT(varchar(36),BatchId) FROM dbo.NageNpcDropX2Batches WHERE RolledBackUtc IS NULL;
