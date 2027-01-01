// Program.cs - demo: press the red button on all four buzzers; each one lights
// up. Run with: dotnet run
//
// SPDX-License-Identifier: Unlicense
using System;
using System.Threading;
using BuzzControllers;

class Program
{
    static void Main()
    {
        using (var buzz = BuzzSet.Open())
        {
            Console.WriteLine("Press the red button on every buzzer.");
            int lit = 0; // LED mask
            while (lit != 0b1111) // until all four LEDs are on
            {
                foreach (var e in buzz.Read()) // waits for a button to change
                {
                    Console.WriteLine(e);
                    if (e.Pressed && e.Button == BuzzButton.Red)
                        buzz.SetLeds(lit |= 1 << e.Player);
                }
            }
            Console.WriteLine("All four buzzers work!");
            Thread.Sleep(1000);
        }
    }
}
