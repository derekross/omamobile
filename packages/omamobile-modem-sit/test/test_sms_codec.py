# SPDX-License-Identifier: MIT
import env  # noqa: F401  (paths and sys.path first)
import unittest
from sms_codec import pack7, unpack7, submit, deliver, received_pdu, number

class CodecTests(unittest.TestCase):
    def test_known_gsm_vector_and_extensions(self):
        self.assertEqual(pack7([104,101,108,108,111]),(5,bytes.fromhex('e8329bfd06')))
        self.assertEqual(unpack7(bytes.fromhex('e8329bfd06'),5),'hello')
        self.assertEqual(unpack7(pack7([27,101,27,20])[1],4),'€^')

    def test_long_text_headers_and_unicode_character_boundaries(self):
        for text in ('a'*161,'^'*81,'🙂'*40):
            parts=submit('+12025550123',text)
            self.assertEqual(len(parts),2)
            contents=[]
            for i,pdu in enumerate(parts):
                self.assertEqual(pdu[0],0x41)
                address_size=(pdu[2]+1)//2
                dcs=pdu[5+address_size]; length=pdu[6+address_size]; data=pdu[7+address_size:]
                self.assertEqual(data[:3],bytes([5,0,3]))
                self.assertEqual(data[4:6],bytes([2,i+1]))
                self.assertLessEqual(len(data),140)
                contents.append(unpack7(data,length,7) if dcs==0 else data[6:].decode('utf-16-be'))
            self.assertEqual(''.join(contents),text)

    def test_delivery_known_text_and_timestamp(self):
        # SMS-DELIVER, international sender, default alphabet, 2026-09-29 UTC.
        pdu=bytes.fromhex('000b912120550521f300006290922143650005e8329bfd06')
        sms=deliver(pdu)
        self.assertEqual(received_pdu(bytes.fromhex('07912120550521f3')+pdu),sms)
        self.assertEqual(sms['number'],'+12025550123')
        self.assertEqual(sms['text'],'hello')
        self.assertTrue(sms['timestamp'].startswith('2026-09-29'))
        with self.assertRaises(ValueError): deliver(pdu[:-1])

    def test_wap_push_keeps_its_bytes_and_port(self):
        # 8-bit SMS-DELIVER with ports 2948/9200 and part 1 of 2 in its header.
        body=bytes.fromhex('01060403be81ea')
        header=bytes.fromhex('0b05040b8423f0000307' '0201')
        pdu=bytes.fromhex('440b912120550521f3000462909221436500')+bytes([len(header)+len(body)])+header+body
        sms=deliver(pdu)
        self.assertEqual((sms['port'],sms['data'],sms['concat'],sms['text']),(2948,body,(7,2,1),''))
        other=deliver(pdu.replace(bytes.fromhex('0b84'),bytes.fromhex('1584')))
        self.assertEqual((other['data'],other['port']),(b'',0x1584))
        self.assertIn('cannot display',other['text'])

    def test_number_and_special_service_rejection(self):
        # NANP (+1) rewrite applies only on NANP home networks.
        self.assertEqual(number('(202) 555-0123', voice=True, home_mcc='310'), '+12025550123')
        self.assertEqual(number('1-202-555-0123', voice=True, home_mcc='302'), '+12025550123')
        self.assertEqual(number('(202) 555-0123', home_mcc='310'), '+12025550123')
        self.assertEqual(number('555-123-4567,,1234', voice=True, home_mcc='310'), '+15551234567,,1234')

        # Non-NANP or unknown home networks keep 10/11-digit local numbers intact.
        self.assertEqual(number('9876543210', voice=True, home_mcc='404'), '9876543210')
        self.assertEqual(number('9876543210', home_mcc='404'), '9876543210')
        self.assertEqual(number('13812345678', voice=True, home_mcc='460'), '13812345678')
        self.assertEqual(number('13812345678', home_mcc=''), '13812345678')

        # CLIR (#31#) works with both NANP domestic rewriting and non-NANP local numbers.
        self.assertEqual(number('#31#(202) 555-0123', voice=True, home_mcc='310'), '#31#+12025550123')
        self.assertEqual(number('#31#9876543210', voice=True, home_mcc='404'), '#31#9876543210')

        # Short codes, local numbers, international prefixes, star codes, and extensions.
        for raw, expected in (
            ('988', '988'),
            ('711', '711'),
            ('211', '211'),
            ('311', '311'),
            ('411', '411'),
            ('611', '611'),
            ('811', '811'),
            ('*86', '*86'),
            ('555-1234', '5551234'),
            ('555-123-4567,,1234', '5551234567,,1234'),
            ('555-123-4567;1234', '5551234567;1234'),
            ('011 44 20 7946 0958', '011442079460958'),
            ('00 44 20 7946 0958', '00442079460958'),
            ('020 7946 0958', '02079460958'),
            ('090-1234-5678', '09012345678'),
            ('0412 345 678', '0412345678'),
        ):
            self.assertEqual(number(raw, voice=True), expected)

        # Emergency numbers are refused with an emergency-specific message.
        for value in ('911', '+911', '112', '+112', '999', '+999', '000', '110', '118', '119', '08',
                      '911,,1', '#31#911', '#31#+911'):
            with self.assertRaisesRegex(ValueError, 'Emergency calling'):
                number(value, voice=True)

        # USSD and malformed numbers are refused without blaming emergency calling.
        for value in ('*123#', '#31#', '12', '+12', '+0000', '+02079460958', '#31#+***', '#31#**911',
                      'abc', '555-123-4567,,', '١٢٣٤٥٦٧٨٩٠'):
            with self.assertRaises(ValueError) as ctx:
                number(value, voice=True)
            self.assertNotIn('emergency', str(ctx.exception).lower())
        with self.assertRaises(ValueError):
            number('+000')
        with self.assertRaises(ValueError):
            number('+911')
